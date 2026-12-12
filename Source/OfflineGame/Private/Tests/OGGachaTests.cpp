#include "Gacha/OGGachaService.h"
#include "Progression/OGHigherOrderProgressionService.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "Characters/OGCharacterSourceDefinition.h"
#include "Content/OGDefinitionLibrary.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
FString MakeGachaTestDirectory()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("Automation"),
        FGuid::NewGuid().ToString(EGuidFormats::Digits));
}

FOGGachaBannerDefinition MakeSingleFeaturedTopBanner()
{
    FOGGachaBannerDefinition Banner;
    Banner.BannerId = FOGContentId(TEXT("test:banner.slice"));
    Banner.PityCategory = TEXT("standard");
    Banner.CurrencyId = FOGContentId(TEXT("test:currency.pull"));
    Banner.PullCost = 100;
    Banner.TopRarity = TEXT("UR");
    Banner.SoftPityStart = 0;
    Banner.HardPity = 1;
    // Single-top fixture cannot represent an independent limited 50/50;
    // the new production validation correctly rejects that dishonest pool.
    Banner.bFeaturedGuaranteeAfterMiss = false;

    FOGGachaPoolEntry Entry;
    Entry.IdentityId = FOGContentId(TEXT("test:character.alpha"));
    Entry.VersionId = FOGContentId(TEXT("test:character.alpha.base"));
    Entry.Rarity = TEXT("UR");
    Entry.Weight = 100;
    Entry.bFeatured = true;
    Banner.Entries.Add(Entry);
    return Banner;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGGachaOrdinaryRateProjectionTest,
    "OfflineGame.Gacha.OrdinaryRateProjection",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGGachaOrdinaryRateProjectionTest::RunTest(const FString&)
{
    auto Banner=MakeSingleFeaturedTopBanner();
    Banner.HardPity=10; Banner.SoftPityStart=3; Banner.SoftPityBonusPerPullBps=1000;
    Banner.bFeaturedGuaranteeAfterMiss=true;
    Banner.Entries[0].Weight=1;
    auto Standard=Banner.Entries[0]; Standard.bFeatured=false; Standard.Weight=3;
    Standard.IdentityId=FOGContentId(TEXT("test:character.beta")); Standard.VersionId=FOGContentId(TEXT("test:character.beta.base"));
    Banner.Entries.Add(Standard);
    auto Other=Standard; Other.Rarity=TEXT("R"); Other.Weight=16;
    Other.IdentityId=FOGContentId(TEXT("test:character.gamma")); Other.VersionId=FOGContentId(TEXT("test:character.gamma.base"));
    Banner.Entries.Add(Other);
    FOGGachaStateRecord State; TArray<FOGGachaEntryChance> Rates; FString Error;
    if (!TestTrue(TEXT("Base rates resolve"),FOGGachaService::CalculateOrdinaryRates(Banner,State,Rates,Error))) return false;
    if (!TestEqual(TEXT("All outcomes represented"),Rates.Num(),3)) return false;
    TestTrue(TEXT("Independent featured split ignores relative top-group weights"),FMath::IsNearlyEqual(Rates[0].Probability,0.1,1e-10));
    TestTrue(TEXT("Standard top probability"),FMath::IsNearlyEqual(Rates[1].Probability,0.1,1e-10));
    TestTrue(TEXT("Lower rarity probability"),FMath::IsNearlyEqual(Rates[2].Probability,0.8,1e-10));
    State.PullsSinceTopRarity=3;
    if (!TestTrue(TEXT("Soft pity resolves"),FOGGachaService::CalculateOrdinaryRates(Banner,State,Rates,Error))) return false;
    TestTrue(TEXT("Soft pity adds percentage points"),FMath::IsNearlyEqual(Rates[0].Probability,0.15,1e-10));
    State.PullsSinceTopRarity=9; State.bFeaturedGuarantee=true;
    if (!TestTrue(TEXT("Hard pity and guarantee resolve"),FOGGachaService::CalculateOrdinaryRates(Banner,State,Rates,Error))) return false;
    TestEqual(TEXT("Guaranteed featured"),Rates[0].Probability,1.0);
    TestEqual(TEXT("No standard top"),Rates[1].Probability,0.0);
    TestEqual(TEXT("No lower tier"),Rates[2].Probability,0.0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGGachaPersistenceAndDuplicateTest,
    "OfflineGame.Gacha.PersistentPityCurrencyAndDuplicateAcquisition",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGGachaPersistenceAndDuplicateTest::RunTest(const FString& Parameters)
{
    const FString Directory = MakeGachaTestDirectory();
    const FString DatabasePath = FPaths::Combine(Directory, TEXT("gacha.db"));
    IFileManager::Get().MakeDirectory(*Directory, true);

    const FOGEntityId RulerId = FOGEntityId::NewId();
    const FOGGachaBannerDefinition Banner = MakeSingleFeaturedTopBanner();
    FOGEntityId FirstManifestationId;
    FOGEntityId SecondManifestationId;

    {
        FOGSQLiteWorldStore Store;
        FString Error;
        TestTrue(TEXT("Open database"), Store.Open(DatabasePath, Error));
        TestEqual(TEXT("Schema version is current"), Store.GetSchemaVersion(Error), FOGSQLiteWorldStore::LatestSchemaVersion());
        TestTrue(TEXT("Persist Ruler"), Store.UpsertEntity(
            RulerId, TEXT("ruler"), 0, TEXT("{}"), Error));
        TestTrue(TEXT("Seed pull currency"), Store.SetResourceBalance(
            RulerId, Banner.CurrencyId, 1000, Error));

        FOGRulerGachaAccessRecord Access;
        Access.RulerId = RulerId;
        Access.bPermanentlyUnlocked = true;
        Access.bHasUnlockedWorldTick = true;
        Access.UnlockedWorldTick = 0;
        Access.UpdatedWorldTick = 0;
        TestTrue(TEXT("Seed already-earned permanent gacha access"),
            Store.UpsertRulerGachaAccess(
                Access,
                Error));

        FOGGachaService Service(Store);
        FOGGachaPullResult First;
        TestTrue(TEXT("First pull succeeds"), Service.Pull(
            Banner, RulerId, 10, 101, First, Error));
        TestFalse(TEXT("First pull is not duplicate"), First.bDuplicateIdentity);
        TestTrue(TEXT("First pull is featured"), First.bFeatured);
        FirstManifestationId = First.ManifestationId;
        TestEqual(TEXT("First pull increments persistent total"),
            First.UpdatedState.TotalPulls, static_cast<int64>(1));

        FOGGachaPullResult Second;
        TestTrue(TEXT("Second pull succeeds"), Service.Pull(
            Banner, RulerId, 20, 202, Second, Error));
        TestTrue(TEXT("Second pull reports Identity already owned"), Second.bDuplicateIdentity);
        SecondManifestationId = Second.ManifestationId;
        TestTrue(TEXT("Repeat acquisition creates a distinct Manifestation"),
            SecondManifestationId != FirstManifestationId);

        TArray<FOGCharacterManifestationRecord> OwnedCopies;
        TestTrue(TEXT("List both same-Identity Manifestations"),
            Store.ListCharacterManifestationsByOwnerAndIdentity(
                RulerId,
                Banner.Entries[0].IdentityId,
                OwnedCopies,
                Error));
        TestEqual(TEXT("Two independent Manifestations are owned"),
            OwnedCopies.Num(), 2);
        if (OwnedCopies.Num() == 2)
        {
            TestEqual(TEXT("First acquisition ordinal"),
                OwnedCopies[0].AcquisitionOrdinal, int64(0));
            TestEqual(TEXT("Second acquisition ordinal"),
                OwnedCopies[1].AcquisitionOrdinal, int64(1));
            TestTrue(TEXT("Each Manifestation retains its own origin event"),
                OwnedCopies[0].OriginPullEventId.IsValid() &&
                OwnedCopies[1].OriginPullEventId.IsValid() &&
                OwnedCopies[0].OriginPullEventId != OwnedCopies[1].OriginPullEventId);
        }

        bool bKnown = false;
        int64 Balance = 0;
        TestTrue(TEXT("Read pull currency"), Store.TryReadResourceBalance(
            RulerId, Banner.CurrencyId, bKnown, Balance, Error));
        TestTrue(TEXT("Currency remains known"), bKnown);
        TestEqual(TEXT("Two costs deducted"), Balance, static_cast<int64>(800));
    }

    {
        FOGSQLiteWorldStore Store;
        FString Error;
        TestTrue(TEXT("Reopen database"), Store.Open(DatabasePath, Error));

        bool bFound = false;
        TArray<FOGCharacterManifestationRecord> OwnedCopies;
        TestTrue(TEXT("List Manifestations after restart"),
            Store.ListCharacterManifestationsByOwnerAndIdentity(
                RulerId,
                Banner.Entries[0].IdentityId,
                OwnedCopies,
                Error));
        TestEqual(TEXT("Both independent Manifestations survive restart"),
            OwnedCopies.Num(), 2);
        if (OwnedCopies.Num() == 2)
        {
            TestTrue(TEXT("First Manifestation ID survives restart"),
                OwnedCopies[0].ManifestationId == FirstManifestationId);
            TestTrue(TEXT("Second Manifestation ID survives restart"),
                OwnedCopies[1].ManifestationId == SecondManifestationId);
        }

        FOGGachaStateRecord State;
        TestTrue(TEXT("Read pity after restart"), Store.TryReadGachaState(
            RulerId, Banner.PityCategory, bFound, State, Error));
        TestTrue(TEXT("Pity survives restart"), bFound);
        TestEqual(TEXT("Total pulls survive restart"),
            State.TotalPulls, static_cast<int64>(2));
        TestEqual(TEXT("Top rarity resets pity"), State.PullsSinceTopRarity, 0);
    }

    IFileManager::Get().DeleteDirectory(*Directory, false, true);
    return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGGachaWideOrdinalTest,
    "OfflineGame.Gacha.WidePersistentAcquisitionOrdinal",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGGachaWideOrdinalTest::RunTest(const FString& Parameters)
{
    const FString Dir=MakeGachaTestDirectory();
    IFileManager::Get().MakeDirectory(*Dir,true);
    const FString Db=FPaths::Combine(Dir,TEXT("wide.db"));
    const auto Ruler=FOGEntityId::NewId();
    const auto Banner=MakeSingleFeaturedTopBanner();
    const int64 Wide=static_cast<int64>(MAX_int32)+37;
    FOGEntityId Acquired; FString Error;
    {
        FOGSQLiteWorldStore Store;
        if (!TestTrue(TEXT("Open"),Store.Open(Db,Error))) return false;
        if (!Store.UpsertEntity(Ruler,TEXT("ruler"),0,TEXT("{}"),Error) ||
            !Store.SetResourceBalance(Ruler,Banner.CurrencyId,1000,Error)) return false;
        FOGRulerGachaAccessRecord Access; Access.RulerId=Ruler;
        Access.bPermanentlyUnlocked=true; Access.bHasUnlockedWorldTick=true;
        if (!Store.UpsertRulerGachaAccess(Access,Error)) return false;
        FOGCharacterManifestationRecord Existing; Existing.ManifestationId=FOGEntityId::NewId();
        Existing.OwningRulerId=Ruler; Existing.IdentityId=Banner.Entries[0].IdentityId;
        Existing.ActiveVersionId=Banner.Entries[0].VersionId; Existing.Level=1;
        Existing.CurrentRarity=Banner.Entries[0].Rarity; Existing.AcquisitionOrdinal=Wide;
        if (!Store.UpsertCharacterManifestation(Existing,0,Error)) return false;
        FOGGachaPullResult Pull; FOGGachaService Service(Store);
        if (!TestTrue(TEXT("Pull after signed-32-bit boundary"),Service.Pull(Banner,Ruler,10,101,Pull,Error))) return false;
        Acquired=Pull.ManifestationId;
        Existing.ManifestationId=FOGEntityId::NewId(); Existing.AcquisitionOrdinal=MAX_int64;
        if (!Store.UpsertCharacterManifestation(Existing,11,Error)) return false;
        TestFalse(TEXT("Signed-64-bit exhaustion fails closed"),Service.Pull(Banner,Ruler,12,102,Pull,Error));
        bool Known=false; int64 Balance=0;
        TestTrue(TEXT("Failed pull preserves balance"),Store.TryReadResourceBalance(Ruler,Banner.CurrencyId,Known,Balance,Error)&&Known&&Balance==900);
        FOGGachaStateRecord State;
        TestTrue(TEXT("Failed pull preserves pity"),Store.TryReadGachaState(Ruler,Banner.PityCategory,Known,State,Error)&&Known&&State.TotalPulls==1);
    }
    {
        FOGSQLiteWorldStore Store;
        if (!Store.Open(Db,Error)) return false;
        bool Found=false; FOGCharacterManifestationRecord Saved;
        TestTrue(TEXT("Exact wide ordinal survives restart"),Store.TryReadCharacterManifestation(Acquired,Found,Saved,Error)&&Found&&Saved.AcquisitionOrdinal==Wide+1);
    }
    IFileManager::Get().DeleteDirectory(*Dir,false,true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGGachaTicketFirstPaymentTest,
    "OfflineGame.Gacha.CompatibleTicketIsConsumedBeforeCurrency",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGGachaTicketFirstPaymentTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeGachaTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("gacha_ticket_first.db"));
    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(
        TEXT("Open database"),
        Store.Open(
            DatabasePath,
            Error));

    const FOGEntityId RulerId =
        FOGEntityId::NewId();
    FOGGachaBannerDefinition Banner =
        MakeSingleFeaturedTopBanner();
    const FOGContentId TicketId(
        TEXT("test:ticket.standard"));
    Banner.CompatibleTicketIds.Add(
        TicketId);

    TestTrue(
        TEXT("Persist Ruler"),
        Store.UpsertEntity(
            RulerId,
            FName(TEXT("ruler")),
            0,
            TEXT("{}"),
            Error));

    FOGRulerGachaAccessRecord Access;
    Access.RulerId =
        RulerId;
    Access.bPermanentlyUnlocked =
        true;
    Access.bHasUnlockedWorldTick =
        true;
    TestTrue(
        TEXT("Persist earned permanent gacha access"),
        Store.UpsertRulerGachaAccess(
            Access,
            Error));

    TestTrue(
        TEXT("Seed one compatible ordinary ticket"),
        Store.SetResourceBalance(
            RulerId,
            TicketId,
            1,
            Error));
    TestTrue(
        TEXT("Seed pull currency"),
        Store.SetResourceBalance(
            RulerId,
            Banner.CurrencyId,
            1000,
            Error));

    FOGGachaService Service(
        Store);
    FOGGachaPullResult TicketPull;
    TestTrue(
        TEXT("Pull succeeds with compatible ticket"),
        Service.Pull(
            Banner,
            RulerId,
            10,
            111,
            TicketPull,
            Error));
    TestTrue(
        TEXT("Result records ticket payment"),
        TicketPull.bUsedTicket);
    TestTrue(
        TEXT("Result records exact ticket resource"),
        TicketPull.PaymentResourceId ==
            TicketId);

    bool bKnown = false;
    int64 Balance = -1;
    TestTrue(
        TEXT("Read ticket after pull"),
        Store.TryReadResourceBalance(
            RulerId,
            TicketId,
            bKnown,
            Balance,
            Error));
    TestTrue(
        TEXT("Compatible ticket was consumed first"),
        bKnown &&
        Balance == 0);

    bKnown = false;
    Balance = -1;
    TestTrue(
        TEXT("Read currency after ticket-funded pull"),
        Store.TryReadResourceBalance(
            RulerId,
            Banner.CurrencyId,
            bKnown,
            Balance,
            Error));
    TestTrue(
        TEXT("Currency is untouched while a ticket was available"),
        bKnown &&
        Balance == 1000);

    FOGGachaPullResult CurrencyPull;
    TestTrue(
        TEXT("Second pull falls back to currency after ticket depletion"),
        Service.Pull(
            Banner,
            RulerId,
            20,
            222,
            CurrencyPull,
            Error));
    TestFalse(
        TEXT("Fallback result is not marked ticket-funded"),
        CurrencyPull.bUsedTicket);
    TestTrue(
        TEXT("Fallback records pull currency resource"),
        CurrencyPull.PaymentResourceId ==
            Banner.CurrencyId);

    bKnown = false;
    Balance = -1;
    TestTrue(
        TEXT("Read currency after fallback pull"),
        Store.TryReadResourceBalance(
            RulerId,
            Banner.CurrencyId,
            bKnown,
            Balance,
            Error));
    TestTrue(
        TEXT("Fallback consumes configured currency cost"),
        bKnown &&
        Balance == 900);

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGGachaD02NativeAdditiveProbabilityTest,
    "OfflineGame.Gacha.D02AdditivePityFeaturedPoolAndHonestTenPullLock",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGGachaD02NativeAdditiveProbabilityTest::RunTest(const FString&)
{
    // Self-contained, entirely noncanonical deterministic test pool.
    // Official D01 all-six MR-top rate profile totals 10,000 basis points.
    FOGGachaBannerDefinition Banner;
    Banner.BannerId = FOGContentId(TEXT("test:banner.all_six_mr_profile_A"));
    Banner.CurrencyId = FOGContentId(TEXT("test:currency.not_real"));
    Banner.PityCategory = TEXT("test:mr_limited");
    Banner.TopRarity = TEXT("MR");
    Banner.SoftPityStart = 50;
    Banner.SoftPityBonusPerPullBps = 500;
    Banner.HardPity = 70;
    Banner.bFeaturedGuaranteeAfterMiss = true;
    const FName Grades[] = {TEXT("R"),TEXT("SR"),TEXT("SSR"),
        TEXT("UR"),TEXT("LR"),TEXT("MR"),TEXT("MR")};
    const int32 Weights[] = {6500,1800,900,450,230,60,60};
    for (int32 Index=0;Index<7;++Index)
    {
        FOGGachaPoolEntry E;
        E.IdentityId = FOGContentId(FString::Printf(
            TEXT("test:character.d02_only_%d"),Index));
        E.VersionId = FOGContentId(FString::Printf(
            TEXT("test:version.d02_only_%d"),Index));
        E.Rarity = Grades[Index];
        E.Weight = Weights[Index];
        E.bFeatured = Index==5;
        Banner.Entries.Add(E);
    }
    FString Error;
    TestTrue(TEXT("Independent featured and standard top pool required"),
        FOGGachaService::ValidateBanner(Banner,Error));
    TestEqual(TEXT("Before 51 base MR chance 1.2%"),
        FOGGachaService::CalculateTopRarityChanceBps(Banner,50),120);
    TestEqual(TEXT("At 51 MR chance 1.2% +5 points =6.2%"),
        FOGGachaService::CalculateTopRarityChanceBps(Banner,51),620);
    TestEqual(TEXT("At 69 chance 96.2%"),
        FOGGachaService::CalculateTopRarityChanceBps(Banner,69),9620);
    TestEqual(TEXT("At 70 hard pity 100%"),
        FOGGachaService::CalculateTopRarityChanceBps(Banner,70),10000);
    Banner.Entries.Pop();
    TestFalse(TEXT("Reject dishonest one-sided featured 50/50 pool"),
        FOGGachaService::ValidateBanner(Banner,Error));
    Banner.Entries.SetNum(1);
    Banner.TopRarity = TEXT("R");
    Banner.bFeaturedGuaranteeAfterMiss = false;
    TestTrue(TEXT("Single-pull banner is valid before ten-pull validation"),
        FOGGachaService::ValidateBanner(Banner,Error));
    FOGSQLiteWorldStore Store; // Not opened: ten-pull MUST reject before writes.
    FOGGachaService Service(Store);
    TArray<FOGGachaPullResult> Results;
    TestFalse(TEXT("Impossible SR+ ten-pull never charges or creates ownership"),
        Service.PullBatch(Banner,FOGEntityId::NewId(),0,42,10,Results,Error));
    TestTrue(TEXT("Ten-pull makes specific safety constraint visible"),
        Error.Contains(TEXT("SR+")));
    TestTrue(TEXT("Blocked ten-pull returned no Manifestations"),
        Results.IsEmpty());
    return true;
}

namespace
{
struct FNativeGachaQuoteFixture
{
    FString Directory=MakeGachaTestDirectory(),Path=FPaths::Combine(Directory,TEXT("quote.db"));
    FOGSQLiteWorldStore Store;
    FOGEntityId Ruler=FOGEntityId::NewId();
    FOGGachaBannerDefinition Banner=MakeSingleFeaturedTopBanner();
    FString Error;
    bool Open()
    {
        Banner.CompatibleTicketIds={FOGContentId(TEXT("test:ticket.first")),FOGContentId(TEXT("test:ticket.second"))};
        FOGRulerGachaAccessRecord Access; Access.RulerId=Ruler; Access.bPermanentlyUnlocked=true;
        Access.bHasUnlockedWorldTick=true;
        return Store.Open(Path,Error) && Store.UpsertEntity(Ruler,TEXT("ruler"),0,TEXT("{}"),Error) &&
            Store.UpsertRulerGachaAccess(Access,Error) && Store.SetResourceBalance(Ruler,Banner.CurrencyId,1000,Error) &&
            Store.SetResourceBalance(Ruler,Banner.CompatibleTicketIds[0],3,Error) &&
            Store.SetResourceBalance(Ruler,Banner.CompatibleTicketIds[1],2,Error);
    }
    int64 Balance(const FOGContentId& Resource)
    { bool Found=false; int64 Amount=-1; Store.TryReadResourceBalance(Ruler,Resource,Found,Amount,Error); return Amount; }
    ~FNativeGachaQuoteFixture() { Store.Close(); IFileManager::Get().DeleteDirectory(*Directory,false,true); }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGGachaDirectMRWorldFantasmTest,
    "OfflineGame.Gacha.Acquisition.DirectMRAwardsExactlyOneOriginWorldFantasm",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGGachaDirectMRWorldFantasmTest::RunTest(const FString&)
{
    FNativeGachaQuoteFixture F;
    if (!F.Open()) return false;
    const auto IdentityId=FOGContentId(TEXT("test:direct_gacha_mr.identity"));
    F.Banner.TopRarity=TEXT("MR");
    F.Banner.Entries[0].IdentityId=IdentityId;
    F.Banner.Entries[0].VersionId=FOGContentId(TEXT("test:direct_gacha_mr.version"));
    F.Banner.Entries[0].Rarity=TEXT("MR");
    FOGGachaService Service(F.Store);
    FOGGachaPullResult Draw;
    TestFalse(TEXT("A visual-only MR offer cannot advertise a grade it cannot award"),
        FOGHigherOrderProgressionService::ValidateGachaDirectMRGradeSource(IdentityId,nullptr,F.Error));
    TestFalse(TEXT("Missing authentic immutable Origin rolls back the selected MR draw"),
        Service.Pull(F.Banner,F.Ruler,5,11,Draw,F.Error));
    TArray<FOGCharacterManifestationRecord> Copies;
    TestTrue(TEXT("Failed origin proof does not retain a partial copy"),
        F.Store.ListCharacterManifestationsByOwnerAndIdentity(F.Ruler,IdentityId,Copies,F.Error) && Copies.IsEmpty());
    TestEqual(TEXT("Missing origin proof does not charge currency"),F.Balance(F.Banner.CurrencyId),int64(1000));

    auto* Library=UOGDefinitionLibrary::Get();
    if (!Library) return false;
    Library->EnsureDiscovered();
    const FString Suffix=FGuid::NewGuid().ToString(EGuidFormats::Digits);
    auto* Package=CreatePackage(*(TEXT("/Game/NoWorldQualification/GachaOrigin_")+Suffix));
    auto* Identity=NewObject<UOGCharacterIdentityAsset>(Package,TEXT("Identity"),RF_Public|RF_Standalone);
    Identity->DefinitionId=IdentityId; Identity->Identity.IdentityId=IdentityId;
    Identity->Identity.DisplayNameKey=TEXT("test.identity.direct_mr");
    Identity->Identity.OriginRarity=TEXT("MR");
    Identity->OriginalSourceReference=TEXT("isolated direct draw origin fixture");
    auto* Bundle=NewObject<UOGDefinitionBundle>(Package,TEXT("Bundle"),RF_Public|RF_Standalone);
    Bundle->BundleId=FOGContentId(TEXT("test:gacha.direct_mr.")+Suffix);
    FOGDefinitionAssetEntry Entry; Entry.System=TEXT("character_identity"); Entry.Id=IdentityId; Entry.Asset=Identity;
    Bundle->Assets={Entry};
    if (!Library->InstallBundle(Bundle,F.Error)) return false;
    ON_SCOPE_EXIT { FString Cleanup; Library->RemoveBundle(Bundle->BundleId,Cleanup); };
    TestTrue(TEXT("Authentic base MR offer resolves its actual immutable grade source"),
        FOGHigherOrderProgressionService::ValidateGachaDirectMRGradeSource(IdentityId,nullptr,F.Error));
    if (!Service.Pull(F.Banner,F.Ruler,5,11,Draw,F.Error)) return false;
    FOGManifestationWorldFantasmStateRecord State; bool Found=false;
    TestTrue(TEXT("First drawn MR grants direct Origin-MR World Negation without an invented field"),
        F.Store.TryReadManifestationWorldFantasmState(Draw.ManifestationId,Found,State,F.Error) && Found &&
        State.UnlockedWorldTick==5 && State.GradeId==FOGContentId(TEXT("core:world_fantasm.world_negation")) &&
        State.ExpressionProfileId.IsEmpty());
    TArray<FOGWorldEvent> History;
    TestTrue(TEXT("The acquisition has one personal World Fantasm history event"),
        F.Store.ListWorldEvents(Draw.ManifestationId,TEXT("progression.world_fantasm_unlocked"),true,10,History,F.Error) &&
        History.Num()==1 && History[0].WorldTick==5);
    FOGGachaPullResult Duplicate;
    if (!Service.Pull(F.Banner,F.Ruler,6,12,Duplicate,F.Error)) return false;
    TestTrue(TEXT("A separate drawn copy has its own acquisition and World Fantasm"),
        Duplicate.ManifestationId!=Draw.ManifestationId &&
        F.Store.TryReadManifestationWorldFantasmState(Duplicate.ManifestationId,Found,State,F.Error) &&
        Found && State.UnlockedWorldTick==6);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGGachaHistoryEncodingTest,
    "OfflineGame.Gacha.History.ExactAuthoredLabelsAndSeed",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGGachaHistoryEncodingTest::RunTest(const FString&)
{
    FNativeGachaQuoteFixture F;
    if (!F.Open()) return false;
    F.Banner.TopRarity=TEXT("UR \"authored\"");
    F.Banner.Entries[0].Rarity=F.Banner.TopRarity;
    FOGGachaPullResult Result;
    if (!FOGGachaService(F.Store).Pull(F.Banner,F.Ruler,5,MAX_int64,Result,F.Error)) return false;
    TArray<FOGWorldEvent> Events;
    if (!F.Store.ListWorldEvents(F.Ruler,TEXT("gacha_pull"),false,5,Events,F.Error) || Events.Num()!=1) return false;
    TSharedPtr<FJsonObject> Payload;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Events[0].PayloadJson),Payload,
            FJsonSerializer::EFlags::StoreNumbersAsStrings) || !Payload) return false;
    FString Rarity;
    TestTrue(TEXT("Authored rarity label survives JSON escaping"),
        Payload->TryGetStringField(TEXT("rarity"),Rarity) && Rarity==F.Banner.TopRarity.ToString());
    const auto* Seed=Payload->Values.Find(TEXT("seed"));
    FString SeedText;
    TestTrue(TEXT("Persisted seed stays a JSON number with all 64 bits intact"),
        Seed && Seed->IsValid() && (*Seed)->Type==EJson::Number && (*Seed)->TryGetString(SeedText) &&
        SeedText==LexToString(MAX_int64));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGGachaReviewedPaymentTest,
    "OfflineGame.Gacha.NativeReview.ExactPaymentReadOnlyAndReplay",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGGachaReviewedPaymentTest::RunTest(const FString&)
{
    FNativeGachaQuoteFixture F; if (!F.Open()) { AddError(F.Error); return false; }
    FOGGachaService Service(F.Store); FOGGachaBatchPreview Quote,Later;
    if (!Service.PreviewBatch(F.Banner,F.Ruler,10,6,Quote,F.Error)) { AddError(F.Error); return false; }
    TestTrue(TEXT("Exact quote is confirmable"),Quote.bCanPull && !Quote.ConfirmationToken.IsEmpty());
    TestTrue(TEXT("Original ticket order precedes currency"),
        Quote.Payments.Num()==3 && Quote.Payments[0].Spend==3 && Quote.Payments[1].Spend==2 && Quote.Payments[2].Spend==100);
    bool Found=false; FOGGachaStateRecord Pity;
    TestTrue(TEXT("Review never writes an initial pity record"),
        F.Store.TryReadGachaState(F.Ruler,F.Banner.PityCategory,Found,Pity,F.Error) && !Found);
    TestEqual(TEXT("Review never charges"),F.Balance(F.Banner.CurrencyId),int64(1000));
    TestTrue(TEXT("World clock progress alone does not invalidate payment confirmation"),
        Service.PreviewBatch(F.Banner,F.Ruler,11,6,Later,F.Error) && Later.ConfirmationToken==Quote.ConfirmationToken);
    TArray<FOGGachaPullResult> Results;
    if (!TestTrue(TEXT("Reviewed payment commits real acquisition"),
        Service.PullBatchReviewed(F.Banner,F.Ruler,11,123,6,Quote.ConfirmationToken,Results,F.Error))) return false;
    TestEqual(TEXT("All actual results are retained"),Results.Num(),6);
    TestEqual(TEXT("Currency pays only the remaining pull"),F.Balance(F.Banner.CurrencyId),int64(900));
    TestEqual(TEXT("First tickets consumed"),F.Balance(F.Banner.CompatibleTicketIds[0]),int64(0));
    TestEqual(TEXT("Second tickets consumed"),F.Balance(F.Banner.CompatibleTicketIds[1]),int64(0));
    TestFalse(TEXT("Same reviewed command cannot purchase again after pity/account changes"),
        Service.PullBatchReviewed(F.Banner,F.Ruler,12,123,6,Quote.ConfirmationToken,Results,F.Error));
    TestEqual(TEXT("Replay never charges again"),F.Balance(F.Banner.CurrencyId),int64(900));
    TArray<FOGCharacterManifestationRecord> Owned;
    TestTrue(TEXT("Only the committed genuine copies remain owned"),
        F.Store.ListCharacterManifestationsByOwnerAndIdentity(F.Ruler,F.Banner.Entries[0].IdentityId,Owned,F.Error) && Owned.Num()==6);
    if (!F.Store.SetResourceBalance(F.Ruler,F.Banner.CurrencyId,1800,F.Error,20)) return false;
    TestFalse(TEXT("Payment review cannot quote a recharge from after the reviewed World tick"),
        Service.PreviewBatch(F.Banner,F.Ruler,19,1,Later,F.Error));
    TestTrue(TEXT("The unchanged policy admits the recharge at its actual tick"),
        Service.PreviewBatch(F.Banner,F.Ruler,20,1,Later,F.Error) && Later.bCanPull);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGGachaReviewedStaleAndOuterTransactionTest,
    "OfflineGame.Gacha.NativeReview.StaleDefinitionWalletAndTransactionOwnership",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::EngineFilter)
bool FOGGachaReviewedStaleAndOuterTransactionTest::RunTest(const FString&)
{
    FNativeGachaQuoteFixture F; if (!F.Open()) { AddError(F.Error); return false; }
    FOGGachaService Service(F.Store); FOGGachaBatchPreview Quote;
    if (!Service.PreviewBatch(F.Banner,F.Ruler,1,1,Quote,F.Error)) return false;
    TArray<FOGGachaPullResult> Results; auto Changed=F.Banner; ++Changed.Entries[0].Weight;
    TestFalse(TEXT("Changed original pool weights invalidate confirmation"),
        Service.PullBatchReviewed(Changed,F.Ruler,1,42,1,Quote.ConfirmationToken,Results,F.Error));
    if (!F.Store.SetResourceBalance(F.Ruler,F.Banner.CompatibleTicketIds[0],4,F.Error)) return false;
    TestFalse(TEXT("Changed displayed ticket balance invalidates confirmation"),
        Service.PullBatchReviewed(F.Banner,F.Ruler,1,42,1,Quote.ConfirmationToken,Results,F.Error));
    if (!Service.PreviewBatch(F.Banner,F.Ruler,1,1,Quote,F.Error) || !F.Store.BeginTransaction(F.Error)) return false;
    FOGGachaBatchPreview Nested;
    TestFalse(TEXT("A review cannot expose uncommitted outer writes"),
        Service.PreviewBatch(F.Banner,F.Ruler,1,1,Nested,F.Error));
    TestFalse(TEXT("A confirmed purchase cannot borrow another root transaction"),
        Service.PullBatchReviewed(F.Banner,F.Ruler,1,42,1,Quote.ConfirmationToken,Results,F.Error));
    TestTrue(TEXT("Rejection leaves the caller's outer transaction intact"),F.Store.IsWriteTransactionActive());
    F.Store.RollbackTransaction(F.Error);
    auto InsufficientGrade=F.Banner;
    InsufficientGrade.TopRarity=TEXT("R");
    InsufficientGrade.Entries[0].Rarity=TEXT("R");
    if (!Service.PreviewBatch(InsufficientGrade,F.Ruler,1,10,Quote,F.Error)) return false;
    TestFalse(TEXT("A pool below SR disables ten-draw confirmation"),Quote.bCanPull);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGGachaAuthoredTenPullFloorTest,
    "OfflineGame.Gacha.AuthoredTenPullFloorPreservesNaturalAndPityResults",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGGachaAuthoredTenPullFloorTest::RunTest(const FString&)
{
    FNativeGachaQuoteFixture F;
    if (!F.Open()) { AddError(F.Error); return false; }
    auto Banner=F.Banner;
    Banner.HardPity=70;
    Banner.Entries[0].Weight=1;
    auto Ordinary=Banner.Entries[0];
    Ordinary.IdentityId=FOGContentId(TEXT("test:identity.ordinary"));
    Ordinary.VersionId=FOGContentId(TEXT("test:version.ordinary"));
    Ordinary.Rarity=TEXT("R");
    Ordinary.Weight=1000000;
    Banner.Entries.Insert(Ordinary,0);
    auto Greater=Ordinary;
    Greater.IdentityId=FOGContentId(TEXT("test:identity.greater"));
    Greater.VersionId=FOGContentId(TEXT("test:version.greater"));
    Greater.Rarity=TEXT("SR");
    Greater.Weight=1;
    Banner.Entries.Add(Greater);
    Banner.TenPullFloorRarity=TEXT("SSR");
    FOGGachaService Service(F.Store);
    FOGGachaBatchPreview Quote;
    if (!TestTrue(TEXT("Review a stronger authored minimum with an eligible higher grade"),
        Service.PreviewBatch(Banner,F.Ruler,10,10,Quote,F.Error) && Quote.bCanPull)) return false;

    auto Impossible=Banner;
    Impossible.TenPullFloorRarity=TEXT("MR");
    FOGGachaBatchPreview NoQuote;
    if (!TestTrue(TEXT("Impossible stronger floor cannot create confirmation"),
        Service.PreviewBatch(Impossible,F.Ruler,10,10,NoQuote,F.Error) && !NoQuote.bCanPull)) return false;
    TArray<FOGGachaPullResult> Results;
    TestFalse(TEXT("Changing a reviewed floor cannot charge the account"),
        Service.PullBatchReviewed(Impossible,F.Ruler,10,42,10,Quote.ConfirmationToken,Results,F.Error));
    TestEqual(TEXT("Failed review preserves currency"),F.Balance(Banner.CurrencyId),int64(1000));
    if (!TestTrue(TEXT("Execute stronger authored floor"),
        Service.PullBatchReviewed(Banner,F.Ruler,10,42,10,Quote.ConfirmationToken,Results,F.Error))) return false;
    if (!TestEqual(TEXT("One atomic batch retains all ten acquisitions"), Results.Num(),10)) return false;
    for (int32 Index=0; Index<9; ++Index)
        TestEqual(TEXT("Early ordinary draws keep their natural grade"),Results[Index].Rarity,FName(TEXT("R")));
    TestEqual(TEXT("Only the below-floor final draw is upgraded"),Results[9].Rarity,FName(TEXT("UR")));
    TestEqual(TEXT("A top-grade floor award resets actual pity"),Results[9].UpdatedState.PullsSinceTopRarity,0);

    auto NaturallyEligible=Banner;
    NaturallyEligible.HardPity=1;
    NaturallyEligible.PityCategory=TEXT("test.natural_floor");
    if (!TestTrue(TEXT("Fund another exact batch"),F.Store.SetResourceBalance(F.Ruler,Banner.CurrencyId,1000,F.Error,11))) return false;
    if (!TestTrue(TEXT("A naturally qualifying hard-pity batch succeeds"),
        Service.PullBatch(NaturallyEligible,F.Ruler,11,42,10,Results,F.Error))) return false;
    for (const auto& Result:Results)
    {
        TestEqual(TEXT("Qualifying result stays at its natural grade"),Result.Rarity,FName(TEXT("UR")));
        TestEqual(TEXT("No replacement RNG follows an eligible batch result"),Result.RngDrawCount,int64(1));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGGachaDesignatedVersionTest,
    "OfflineGame.Gacha.NativeReview.DesignatedVersionAndPayment",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOGGachaDesignatedVersionTest::RunTest(const FString&)
{
    FNativeGachaQuoteFixture F;
    if (!F.Open()) { AddError(F.Error); return false; }
    FOGGachaSelectorTicket Ticket;
    Ticket.ResourceId = FOGContentId(TEXT("test:ticket.selection"));
    Ticket.DisplayName = FText::FromString(TEXT("Version selection"));
    Ticket.Choices.Add(F.Banner.Entries[0]);
    FOGGachaPoolEntry OtherVersion = Ticket.Choices[0];
    OtherVersion.VersionId = FOGContentId(TEXT("test:character.alpha.other"));
    OtherVersion.Rarity = TEXT("SR");
    OtherVersion.Weight = 0;
    Ticket.Choices.Add(OtherVersion);
    F.Banner.CompatibleSelectorTickets.Add(Ticket);
    if (!F.Store.SetResourceBalance(F.Ruler,Ticket.ResourceId,1,F.Error)) return false;

    FOGGachaService Service(F.Store);
    FOGGachaBatchPreview Quote;
    TArray<FOGGachaPullResult> Results;
    TestFalse(TEXT("Selector ticket requires an exact choice"),
        Service.PreviewBatch(F.Banner,F.Ruler,10,1,Quote,F.Error,Ticket.ResourceId));
    if (!Service.PreviewBatch(F.Banner,F.Ruler,10,1,Quote,F.Error,Ticket.ResourceId,OtherVersion.VersionId))
    { AddError(F.Error); return false; }
    TestFalse(TEXT("A different eligible choice invalidates the reviewed payment"),
        Service.PullBatchReviewed(F.Banner,F.Ruler,10,42,1,Quote.ConfirmationToken,Results,F.Error,
            Ticket.ResourceId,Ticket.Choices[0].VersionId));
    TestEqual(TEXT("Choice mismatch leaves the ticket intact"),F.Balance(Ticket.ResourceId),int64(1));
    if (!Service.PullBatchReviewed(F.Banner,F.Ruler,10,42,1,Quote.ConfirmationToken,Results,F.Error,
        Ticket.ResourceId,OtherVersion.VersionId) || Results.Num()!=1)
    { AddError(F.Error); return false; }
    const auto& Result = Results[0];
    TestTrue(TEXT("Selected Version is awarded even at ordinary hard pity"),
        Result.IdentityId==OtherVersion.IdentityId && Result.VersionId==OtherVersion.VersionId &&
        Result.Rarity==OtherVersion.Rarity && Result.ManifestationId.IsValid());
    TestTrue(TEXT("Selection consumes no draw or ordinary currency"),
        Result.RngDrawCount==0 && !Result.bAdvancedBannerPity && F.Balance(F.Banner.CurrencyId)==1000);
    TestEqual(TEXT("The selected ticket is spent once"),F.Balance(Ticket.ResourceId),int64(0));
    bool Found = false;
    FOGGachaStateRecord Pity;
    TestTrue(TEXT("Selection does not even create an ordinary pity record"),
        F.Store.TryReadGachaState(F.Ruler,F.Banner.PityCategory,Found,Pity,F.Error) && !Found);
    return true;
}

#endif
