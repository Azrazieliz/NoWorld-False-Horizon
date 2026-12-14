#include "Gacha/OGGachaService.h"
#include "Gacha/OGRulerGachaAccessService.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "Runtime/OGFoundationStrategicRuntime.h"
#include "World/OGSovereigntyService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGWorldTimeService.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "UI/OGUiViewModelService.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"

namespace
{
FString MakeSovereigntyTestDirectory()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("Automation"),
        FGuid::NewGuid().ToString(
            EGuidFormats::Digits));
}

bool PersistRuler(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& RulerId,
    FString& Error)
{
    return Store.UpsertEntity(
        RulerId,
        TEXT("ruler"),
        0,
        TEXT("{}"),
        Error);
}

bool PersistLocationAndTerritory(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& LocationId,
    const FOGEntityId& TerritoryId,
    const FOGEntityId& CachedRulerId,
    bool bMain,
    FString& Error)
{
    FOGLocationRecord Location;
    Location.LocationId =
        LocationId;
    Location.Kind =
        FName(TEXT("region"));

    if (!Store.UpsertLocation(
            Location,
            0,
            Error))
    {
        return false;
    }

    FOGTerritoryRecord Territory;
    Territory.TerritoryId =
        TerritoryId;
    Territory.RulerId =
        CachedRulerId;
    Territory.RootLocationId =
        LocationId;
    Territory.bMainTerritory =
        bMain;
    Territory.Population = 1;
    Territory.ControlState =
        FName(TEXT("controlled"));

    return Store.UpsertTerritory(
        Territory,
        0,
        Error);
}

FOGTerritoryClaimRecord MakeEffectiveClaim(
    const FOGEntityId& ClaimId,
    const FOGEntityId& TerritoryId,
    const FOGEntityId& RulerId,
    int64 StartTick,
    int32 StrengthBps)
{
    FOGTerritoryClaimRecord Claim;
    Claim.ClaimId = ClaimId;
    Claim.TerritoryId =
        TerritoryId;
    Claim.RulerId =
        RulerId;
    Claim.ClaimKind =
        FName(TEXT("control"));
    Claim.ControlState =
        FName(TEXT("controlled"));
    Claim.ControlStrengthBps =
        StrengthBps;
    Claim.ClaimStartWorldTick =
        StartTick;
    Claim.bHasEffectiveControlStart =
        true;
    Claim.EffectiveControlStartWorldTick =
        StartTick;
    Claim.UpdatedWorldTick =
        StartTick;
    return Claim;
}

FOGCalendarElapsedResolver MakeTestCalendarResolver(
    int64 MonthTicks)
{
    return [MonthTicks](
        const FOGCalendarElapsedQuery& Query,
        bool& bOutElapsed,
        FString& OutError)
    {
        OutError.Reset();
        bOutElapsed = false;

        if (Query.DurationKind !=
                FName(TEXT("month")) ||
            Query.DurationCount != 1 ||
            MonthTicks <= 0)
        {
            OutError =
                TEXT("Unexpected test calendar query.");
            return false;
        }

        const int64 Elapsed =
            Query.EndLocalTick -
            Query.StartLocalTick;
        bOutElapsed =
            Query.bStrictlyMoreThan
                ? Elapsed > MonthTicks
                : Elapsed >= MonthTicks;
        return true;
    };
}

bool PersistTestTimeDomain(
    FOGSQLiteWorldStore& Store,
    const FOGEntityId& TimeDomainId,
    FString& Error)
{
    FOGTimeDomainRecord Domain;
    Domain.TimeDomainId =
        TimeDomainId;
    Domain.RateNumerator = 1;
    Domain.RateDenominator = 1;
    Domain.CalendarId =
        FOGContentId(
            TEXT("test:calendar.sovereignty"));

    FOGWorldTimeService Time(
        Store);
    return Time.SaveTimeDomain(
        Domain,
        0,
        Error);
}

FOGGachaBannerDefinition MakeAccessGateBanner()
{
    FOGGachaBannerDefinition Banner;
    Banner.BannerId =
        FOGContentId(TEXT("test:banner.access_gate"));
    Banner.PityCategory =
        FName(TEXT("access_gate"));
    Banner.CurrencyId =
        FOGContentId(TEXT("test:currency.access_gate"));
    Banner.PullCost = 100;
    Banner.TopRarity =
        FName(TEXT("UR"));
    Banner.SoftPityStart = 0;
    Banner.HardPity = 1;

    FOGGachaPoolEntry Entry;
    Entry.IdentityId =
        FOGContentId(TEXT("test:character.access_gate"));
    Entry.VersionId =
        FOGContentId(TEXT("test:character.access_gate.base"));
    Entry.Rarity =
        FName(TEXT("UR"));
    Entry.Weight = 1;
    Entry.bFeatured = true;
    Banner.Entries.Add(Entry);
    return Banner;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOGPersonalMainTerritoryTest,
    "OfflineGame.WorldState.Sovereignty.PersonalDesignationSurvivesJointControlAndNotLoss",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FOGPersonalMainTerritoryTest::RunTest(const FString&)
{
    const FString Directory=MakeSovereigntyTestDirectory();
    IFileManager::Get().MakeDirectory(*Directory,true);
    const FString Database=FPaths::Combine(Directory,TEXT("main.db"));
    FOGSQLiteWorldStore Store;
    FString Error;
    const auto A=FOGEntityId::NewId(),B=FOGEntityId::NewId();
    const auto First=FOGEntityId::NewId(),Second=FOGEntityId::NewId(),Shared=FOGEntityId::NewId(),Other=FOGEntityId::NewId();
    const auto SharedSite=FOGEntityId::NewId();
    if (!Store.Open(Database,Error) || !PersistRuler(Store,A,Error) || !PersistRuler(Store,B,Error) ||
        !PersistLocationAndTerritory(Store,FOGEntityId::NewId(),First,A,true,Error) ||
        !PersistLocationAndTerritory(Store,FOGEntityId::NewId(),Second,B,true,Error) ||
        !PersistLocationAndTerritory(Store,SharedSite,Shared,{},false,Error) ||
        !PersistLocationAndTerritory(Store,FOGEntityId::NewId(),Other,A,false,Error)) return false;
    auto Primary=MakeEffectiveClaim(FOGEntityId::NewId(),First,A,1,10000);
    auto JointA=MakeEffectiveClaim(FOGEntityId::NewId(),Shared,A,1,10000);
    auto JointB=MakeEffectiveClaim(FOGEntityId::NewId(),Shared,B,1,10000);
    auto Separate=MakeEffectiveClaim(FOGEntityId::NewId(),Second,B,1,10000);
    JointA.StateJson=JointB.StateJson=Separate.StateJson=TEXT("{\"co_sovereignty_id\":\"test:joint\"}");
    if (!Store.UpsertTerritoryClaim(Primary,1,Error) || !Store.UpsertTerritoryClaim(Separate,1,Error) ||
        !Store.UpsertTerritoryClaim(MakeEffectiveClaim(FOGEntityId::NewId(),Other,A,1,10000),1,Error) ||
        !Store.UpsertTerritoryClaim(JointA,1,Error) || !Store.UpsertTerritoryClaim(JointB,1,Error)) return false;
    FOGSovereigntyService Sovereignty(Store);
    FOGTerritoryControlService Control(Store);
    const auto IsMain=[&](const FOGEntityId& Ruler,const FOGEntityId& Expected,int64 Tick)
    {
        FOGTerritoryViewModel View;
        if (!FOGUiViewModelService(Store).BuildTerritory(Ruler,{},View,Error,Tick)) return false;
        int32 Count=0;
        for (const auto& Row:View.Territories)
            if (Row.bMainTerritory)
            {
                if (Row.TerritoryId!=Expected) return false;
                ++Count;
            }
        return Count==int32(Expected.IsValid());
    };
    bool Secured=false;
    TestTrue(TEXT("Reciprocal claims secure the shared place"),
        Control.HasSecuredControlAtLocation(SharedSite,A,Shared,1,Secured,Error) && Secured);
    const auto Move=FOGEntityId::NewId();
    TestTrue(TEXT("Replacing the sole-owner cache works in either row order"),
        Sovereignty.SetMainTerritory(A,Other,Move,2,Error) && IsMain(A,Other,2) &&
        Sovereignty.SetMainTerritory(A,First,FOGEntityId::NewId(),3,Error) && IsMain(A,First,3));
    TestTrue(TEXT("Selecting a shared Main Territory does not overwrite the other Ruler"),
        Sovereignty.SetMainTerritory(A,Shared,FOGEntityId::NewId(),4,Error) &&
        IsMain(A,Shared,4) && IsMain(B,Second,4));
    TestTrue(TEXT("An older observation uses the earlier choice, not a future designation"),IsMain(A,First,3));
    TestTrue(TEXT("Both co-sovereigns may select the same Main Territory"),
        Sovereignty.SetMainTerritory(B,Shared,FOGEntityId::NewId(),5,Error) && IsMain(A,Shared,5) && IsMain(B,Shared,5));
    if (!Sovereignty.SetMainTerritory(B,Second,FOGEntityId::NewId(),6,Error) ||
        !Sovereignty.SetMainTerritory(A,First,FOGEntityId::NewId(),6,Error)) return false;
    Store.Close();
    if (!Store.Open(Database,Error)) return false;
    TestTrue(TEXT("A repeated historical receipt does not reapply an obsolete choice"),
        Sovereignty.SetMainTerritory(A,Other,Move,7,Error) && IsMain(A,First,7) && IsMain(B,Second,7));
    if (!Store.UpsertTerritoryClaim(MakeEffectiveClaim(FOGEntityId::NewId(),First,B,8,10000),8,Error)) return false;
    bool Found=false,Expired=false;
    FOGTerritoryRecord Changed;
    TestTrue(TEXT("Displacement preserves only the former Ruler's grace, not a second capital for the new owner"),
        Control.BeginDisplacement(Primary.ClaimId,9,12,Error) && IsMain(A,First,9) && IsMain(B,Second,9) &&
        Store.TryReadTerritory(First,Found,Changed,Error) && Found && Changed.RulerId==B && !Changed.bMainTerritory);
    TestTrue(TEXT("Expiry removes the personal designation and the lost holding from ordinary observation"),
        Control.ExpireReclamationIfDue(Primary.ClaimId,13,Expired,Error) && Expired && IsMain(A,{},13) && IsMain(B,Second,13));
    FOGTerritoryViewModel View;
    TestTrue(TEXT("Lost Territory is not an entitlement to inspect live Domain state"),
        FOGUiViewModelService(Store).BuildTerritory(A,First,View,Error,13) &&
        !View.Territories.ContainsByPredicate([&](const auto& Row){return Row.TerritoryId==First;}));
    FOGLocationTerritoryRecord Overlap;
    Overlap.LocationId=SharedSite; Overlap.TerritoryId=Second; Overlap.CoverageBps=10000;
    TestTrue(TEXT("The same agreement name on a foreign overlapping Territory is not reciprocal joint control"),
        Store.UpsertLocationTerritory(Overlap,Error,14) &&
        Control.HasSecuredControlAtLocation(SharedSite,A,Shared,14,Secured,Error) && !Secured);
    Store.Close();
    IFileManager::Get().DeleteDirectory(*Directory,false,true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGTerritoryReclamationAndSovereigntyTest,
    "OfflineGame.Sovereignty.OverlappingClaimsReclamationAndPermanentGachaUnlock",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGTerritoryReclamationAndSovereigntyTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeSovereigntyTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("sovereignty.db"));
    IFileManager::Get().MakeDirectory(
        *Directory,
        true);

    FOGSQLiteWorldStore Store;
    FString Error;
    TestTrue(
        TEXT("Open current-schema database"),
        Store.Open(
            DatabasePath,
            Error));
    TestEqual(
        TEXT("Schema version is current"),
        Store.GetSchemaVersion(Error),
        FOGSQLiteWorldStore::LatestSchemaVersion());

    const FOGEntityId RulerA =
        FOGEntityId::NewId();
    const FOGEntityId RulerB =
        FOGEntityId::NewId();
    const FOGEntityId LocationId =
        FOGEntityId::NewId();
    const FOGEntityId TerritoryId =
        FOGEntityId::NewId();
    const FOGEntityId ClaimAId =
        FOGEntityId::NewId();
    const FOGEntityId ClaimBId =
        FOGEntityId::NewId();
    const FOGEntityId TimeDomainId =
        FOGEntityId::NewId();

    TestTrue(
        TEXT("Persist authored test Time Domain"),
        PersistTestTimeDomain(
            Store,
            TimeDomainId,
            Error));

    const FOGCalendarElapsedResolver CalendarResolver =
        MakeTestCalendarResolver(
            70);

    TestTrue(
        TEXT("Persist Ruler A"),
        PersistRuler(
            Store,
            RulerA,
            Error));
    TestTrue(
        TEXT("Persist Ruler B"),
        PersistRuler(
            Store,
            RulerB,
            Error));
    TestTrue(
        TEXT("Persist Territory and normalized root relation"),
        PersistLocationAndTerritory(
            Store,
            LocationId,
            TerritoryId,
            RulerA,
            true,
            Error));

    FOGTerritoryClaimRecord ClaimA =
        MakeEffectiveClaim(
            ClaimAId,
            TerritoryId,
            RulerA,
            10,
            9000);
    FOGTerritoryClaimRecord ClaimB =
        MakeEffectiveClaim(
            ClaimBId,
            TerritoryId,
            RulerB,
            20,
            8000);

    TestTrue(
        TEXT("Persist first overlapping claim"),
        Store.UpsertTerritoryClaim(
            ClaimA,
            10,
            Error));
    TestTrue(
        TEXT("Persist second overlapping claim"),
        Store.UpsertTerritoryClaim(
            ClaimB,
            20,
            Error));

    FOGTerritoryControlService Control(
        Store);
    FOGTerritoryEffectiveControlResult Effective;
    TestTrue(
        TEXT("Evaluate overlapping effective control"),
        Control.EvaluateEffectiveControl(
            TerritoryId,
            25,
            Effective,
            Error));
    TestEqual(
        TEXT("Both genuine effective controllers are preserved"),
        Effective.EffectiveRulerIds.Num(),
        2);
    TestTrue(
        TEXT("Overlapping effective control is contested"),
        Effective.bContested);

    TArray<FOGTerritoryClaimRecord> LocationClaims;
    TestTrue(
        TEXT("List active claims for physical location"),
        Control.ListActiveClaimsForLocation(
            LocationId,
            LocationClaims,
            Error));
    TestEqual(
        TEXT("Location sees both claims"),
        LocationClaims.Num(),
        2);

    FOGRulerGachaAccessService Access(
        Store);
    FOGRulerGachaAccessRecord AccessState;
    TestTrue(
        TEXT("Start gacha qualification under effective control"),
        Access.RefreshGachaQualification(
            RulerA,
            10,
            TimeDomainId,
            CalendarResolver,
            AccessState,
            Error));
    TestTrue(
        TEXT("Qualification start is persisted"),
        AccessState.bHasQualificationStart);
    TestEqual(
        TEXT("Qualification starts from first observed valid control"),
        AccessState.QualificationStartWorldTick,
        static_cast<int64>(10));

    FOGSovereigntyService Sovereignty(
        Store);
    FOGRulerSovereigntyStateRecord SovereigntyState;
    TestTrue(
        TEXT("Project Overlord state when external requirements are met"),
        Sovereignty.RefreshSovereigntyState(
            RulerA,
            25,
            true,
            TEXT("{\"test_scope\":\"high_order\"}"),
            SovereigntyState,
            Error));
    TestEqual(
        TEXT("Overlord is the active universal title"),
        SovereigntyState.CurrentTitle,
        FName(TEXT("overlord")));
    TestEqual(
        TEXT("Historical peak records Overlord"),
        SovereigntyState.HistoricalPeakTitle,
        FName(TEXT("overlord")));

    // The deadline value is supplied by the authoritative calendar/time layer.
    // Territory control deliberately does not invent a day-to-tick ratio.
    TestTrue(
        TEXT("Begin five-day reclamation state using supplied deadline"),
        Control.BeginDisplacement(
            ClaimAId,
            30,
            80,
            Error));

    FOGFoundationStrategicRuntime Strategy(Store);
    FOGFoundationStrategicContext Ordinary;
    Ordinary.OwnerId = RulerA;
    Ordinary.ClaimId = ClaimAId;
    FOGFoundationStrategicCommand Reclaim;
    Reclaim.Action = EOGFoundationStrategicAction::ReclaimClaim;
    Reclaim.WorldTick = 31;
    FOGFoundationStrategicCommandResult DirectResult;
    TestFalse(TEXT("Ownership and a valid deadline cannot substitute for regained control"),
        Strategy.Execute(Ordinary, Reclaim, DirectResult, Error));
    TestFalse(TEXT("Ordinary strategy does not expose a universal reclaim action"),
        FOGFoundationStrategicRuntime::GetMenuEntries(Ordinary).ContainsByPredicate([](const auto& Entry)
        { return Entry.Action == EOGFoundationStrategicAction::ReclaimClaim; }));
    bool bClaimStillFound = false;
    FOGTerritoryClaimRecord StillDisplaced;
    TestTrue(TEXT("The rejected action leaves displaced sovereignty intact"),
        Store.TryReadTerritoryClaim(ClaimAId, bClaimStillFound, StillDisplaced, Error) &&
        bClaimStillFound && StillDisplaced.ControlState == TEXT("displaced"));

    TestTrue(
        TEXT("Suspend gacha qualification during reclamation grace"),
        Access.RefreshGachaQualification(
            RulerA,
            30,
            TimeDomainId,
            CalendarResolver,
            AccessState,
            Error));
    TestTrue(
        TEXT("Grace preserves original qualification start"),
        AccessState.bHasQualificationStart);
    TestEqual(
        TEXT("Grace does not reset qualification start"),
        AccessState.QualificationStartWorldTick,
        static_cast<int64>(10));
    TestTrue(
        TEXT("Qualification suspension is explicit"),
        AccessState.bHasQualificationSuspendedTick);

    TestTrue(
        TEXT("Reclaiming exactly at the deadline is allowed"),
        Control.ReclaimTerritory(
            ClaimAId,
            80,
            Error));

    TestTrue(
        TEXT("Resume qualification after reclamation"),
        Access.RefreshGachaQualification(
            RulerA,
            80,
            TimeDomainId,
            CalendarResolver,
            AccessState,
            Error));
    TestEqual(
        TEXT("Reclamation preserves continuous qualification origin"),
        AccessState.QualificationStartWorldTick,
        static_cast<int64>(10));
    TestFalse(
        TEXT("Reclamation clears suspension"),
        AccessState.bHasQualificationSuspendedTick);

    TestTrue(
        TEXT("Authoritative calendar can confirm strictly more than one month"),
        Access.RefreshGachaQualification(
            RulerA,
            81,
            TimeDomainId,
            CalendarResolver,
            AccessState,
            Error));
    TestTrue(
        TEXT("More-than-one-month qualification permanently unlocks gacha"),
        AccessState.bPermanentlyUnlocked);
    TestTrue(
        TEXT("Unlock tick is persisted"),
        AccessState.bHasUnlockedWorldTick);

    TestTrue(
        TEXT("Displace again after permanent unlock"),
        Control.BeginDisplacement(
            ClaimAId,
            90,
            140,
            Error));

    bool bExpired = false;
    TestTrue(
        TEXT("Expire reclamation after deadline"),
        Control.ExpireReclamationIfDue(
            ClaimAId,
            141,
            bExpired,
            Error));
    TestTrue(
        TEXT("Expired grace produces true Territory loss"),
        bExpired);

    TestTrue(
        TEXT("Refresh access after total continuity break"),
        Access.RefreshGachaQualification(
            RulerA,
            141,
            TimeDomainId,
            CalendarResolver,
            AccessState,
            Error));
    TestTrue(
        TEXT("Permanent gacha unlock survives later Territory loss"),
        AccessState.bPermanentlyUnlocked);

    TestTrue(
        TEXT("Refresh sovereignty after Territory loss"),
        Sovereignty.RefreshSovereigntyState(
            RulerA,
            141,
            false,
            TEXT("{}"),
            SovereigntyState,
            Error));
    TestEqual(
        TEXT("No active sovereignty title remains after grace expires"),
        SovereigntyState.CurrentTitle,
        FName(TEXT("none")));
    TestEqual(
        TEXT("Historical Overlord peak survives loss"),
        SovereigntyState.HistoricalPeakTitle,
        FName(TEXT("overlord")));

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FOGGachaAccessGateAndManifestationAnchorTest,
    "OfflineGame.Gacha.AccessGateAndFirstTerritoryAnchor",
    EAutomationTestFlags_ApplicationContextMask |
        EAutomationTestFlags::EngineFilter)

bool FOGGachaAccessGateAndManifestationAnchorTest::RunTest(
    const FString& Parameters)
{
    const FString Directory =
        MakeSovereigntyTestDirectory();
    const FString DatabasePath =
        FPaths::Combine(
            Directory,
            TEXT("gacha_access.db"));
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
    const FOGEntityId LocationId =
        FOGEntityId::NewId();
    const FOGEntityId TerritoryId =
        FOGEntityId::NewId();
    const FOGEntityId ClaimId =
        FOGEntityId::NewId();
    const FOGEntityId TimeDomainId =
        FOGEntityId::NewId();
    const FOGGachaBannerDefinition Banner =
        MakeAccessGateBanner();

    TestTrue(
        TEXT("Persist authored test Time Domain"),
        PersistTestTimeDomain(
            Store,
            TimeDomainId,
            Error));

    const FOGCalendarElapsedResolver CalendarResolver =
        MakeTestCalendarResolver(
            1);

    TestTrue(
        TEXT("Persist Ruler"),
        PersistRuler(
            Store,
            RulerId,
            Error));
    TestTrue(
        TEXT("Persist main Territory"),
        PersistLocationAndTerritory(
            Store,
            LocationId,
            TerritoryId,
            RulerId,
            true,
            Error));

    FOGTerritoryClaimRecord Claim =
        MakeEffectiveClaim(
            ClaimId,
            TerritoryId,
            RulerId,
            0,
            10000);
    TestTrue(
        TEXT("Persist effective Territory claim"),
        Store.UpsertTerritoryClaim(
            Claim,
            0,
            Error));

    TestTrue(
        TEXT("Seed pull currency"),
        Store.SetResourceBalance(
            RulerId,
            Banner.CurrencyId,
            500,
            Error));

    FOGGachaService Gacha(
        Store);
    FOGGachaPullResult LockedPull;
    TestFalse(
        TEXT("Locked Ruler cannot pull"),
        Gacha.Pull(
            Banner,
            RulerId,
            1,
            1001,
            LockedPull,
            Error));

    bool bKnown = false;
    int64 Balance = -1;
    TestTrue(
        TEXT("Read currency after rejected pull"),
        Store.TryReadResourceBalance(
            RulerId,
            Banner.CurrencyId,
            bKnown,
            Balance,
            Error));
    TestTrue(
        TEXT("Rejected pull leaves currency untouched"),
        bKnown &&
        Balance == 500);

    bool bGachaStateFound = false;
    FOGGachaStateRecord GachaState;
    TestTrue(
        TEXT("Read gacha state after rejected pull"),
        Store.TryReadGachaState(
            RulerId,
            Banner.PityCategory,
            bGachaStateFound,
            GachaState,
            Error));
    TestFalse(
        TEXT("Rejected pull does not mutate pity state"),
        bGachaStateFound);

    FOGRulerGachaAccessService Access(
        Store);
    FOGRulerGachaAccessRecord AccessState;
    TestTrue(
        TEXT("Begin qualification"),
        Access.RefreshGachaQualification(
            RulerId,
            0,
            TimeDomainId,
            CalendarResolver,
            AccessState,
            Error));
    TestTrue(
        TEXT("Complete more-than-one-month qualification"),
        Access.RefreshGachaQualification(
            RulerId,
            2,
            TimeDomainId,
            CalendarResolver,
            AccessState,
            Error));

    FOGGachaPullResult Pull;
    TestTrue(
        TEXT("Permanently unlocked Ruler can pull"),
        Gacha.Pull(
            Banner,
            RulerId,
            3,
            1002,
            Pull,
            Error));

    bool bManifestationFound = false;
    FOGCharacterManifestationRecord Manifestation;
    TestTrue(
        TEXT("Read acquired Manifestation"),
        Store.TryReadCharacterManifestation(
            Pull.ManifestationId,
            bManifestationFound,
            Manifestation,
            Error));
    TestTrue(
        TEXT("Acquired Manifestation exists"),
        bManifestationFound);
    TestFalse(
        TEXT("Acquisition alone does not perform first World Mode anchoring"),
        Manifestation.WorldModeAnchorTerritoryId.IsValid());

    FOGTerritoryControlService Control(
        Store);
    FOGEntityId AnchoredTerritoryId;
    TestFalse(TEXT("Physical route cannot use a preferred Territory without current Ruler presence"),
        Control.AnchorManifestationAtWorldLocation(RulerId, Pull.ManifestationId, LocationId, 4, AnchoredTerritoryId, Error));
    const FOGEntityId PhysicalLocationId = FOGEntityId::NewId(), PhysicalTerritoryId = FOGEntityId::NewId();
    if (!PersistLocationAndTerritory(Store, PhysicalLocationId, PhysicalTerritoryId, RulerId, false, Error) ||
        !Store.UpsertTerritoryClaim(MakeEffectiveClaim(FOGEntityId::NewId(), PhysicalTerritoryId, RulerId, 0, 10000), 0, Error))
        return false;
    FOGLocationTerritoryRecord Membership;
    Membership.LocationId = PhysicalLocationId; Membership.TerritoryId = PhysicalTerritoryId;
    FOGWorldPresenceRecord Presence;
    Presence.EntityId = RulerId; Presence.LocationId = PhysicalLocationId;
    Presence.UpdatedWorldTick = 4;
    Presence.MovementContext = TEXT("world");
    if (!Store.UpsertWorldPresence(Presence, Error)) return false;
    TestFalse(TEXT("Unmapped physical Location cannot anchor to a preferred remote Territory"),
        Control.AnchorManifestationAtWorldLocation(RulerId, Pull.ManifestationId, PhysicalLocationId, 4, AnchoredTerritoryId, Error));
    if (!Store.UpsertLocationTerritory(Membership, Error, 4)) return false;
    TestFalse(TEXT("Stale presence cannot establish a first anchor"),
        Control.AnchorManifestationAtWorldLocation(RulerId, Pull.ManifestationId, PhysicalLocationId, 5, AnchoredTerritoryId, Error));
    TestTrue(TEXT("Current physical membership establishes first anchor even when another holding is preferred"),
        Control.AnchorManifestationAtWorldLocation(RulerId, Pull.ManifestationId, PhysicalLocationId, 4, AnchoredTerritoryId, Error));
    TestTrue(
        TEXT("Explicit roster anchoring selects effective physical Territory"),
        AnchoredTerritoryId ==
            PhysicalTerritoryId);

    bManifestationFound = false;
    Manifestation = FOGCharacterManifestationRecord();
    TestTrue(
        TEXT("Read explicitly anchored Manifestation"),
        Store.TryReadCharacterManifestation(
            Pull.ManifestationId,
            bManifestationFound,
            Manifestation,
            Error));
    TestTrue(
        TEXT("Explicit first anchor is persisted"),
        bManifestationFound &&
        Manifestation.WorldModeAnchorTerritoryId ==
            PhysicalTerritoryId);
    TestEqual(
        TEXT("Anchor tick matches explicit roster anchoring tick"),
        Manifestation.WorldModeAnchorTick,
        static_cast<int64>(4));

    Store.Close();
    IFileManager::Get().DeleteDirectory(
        *Directory,
        false,
        true);
    return true;
}

#endif
