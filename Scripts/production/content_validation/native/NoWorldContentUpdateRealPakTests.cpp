// OPTIONAL TEST HARNESS, NOT COMPILED IN THIS KIT.
// Copy ONLY into an authorized disposable test project, compile once before
// qualifying the fixed native baseline. Never embed a fixture trust path in Shipping.
#include "Persistence/OGSQLiteWorldStore.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"
#include "Runtime/OGAuthenticatedPackageDelivery.h"
#include "Runtime/OGOptionalPackageHost.h"
#include "Runtime/OGPackageManagerService.h"
#include "Content/OGDefinitionLibrary.h"
#include "UI/OGGate12CharacterVisualCatalog.h"
#include "Characters/OGCharacterAppearanceDefinition.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "World/OGWorldDirectorService.h"
#include "World/OGWorldRegionManifest.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "IPlatformCrypto.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/GarbageCollection.h"
#include "Engine/World.h"

namespace
{
struct FKitPak
{
    FOGTrustedOptionalPackageInstall Expected;
    FString Pak;
    FString ManifestFile;
};
static bool ComputeManifestSha256(const TArray<uint8>& Bytes,FString& Hash)
{
    auto Context=IPlatformCrypto::Get().CreateContext();
    if (!Context || Bytes.IsEmpty()) return false;
    auto Hasher=Context->CreateSHA256Hasher();
    uint8 Digest[32];
    if (Hasher.Init()!=EPlatformCryptoResult::Success ||
        Hasher.Update(MakeArrayView<const uint8>(Bytes.GetData(),Bytes.Num()))!=EPlatformCryptoResult::Success ||
        Hasher.Finalize(MakeArrayView(Digest))!=EPlatformCryptoResult::Success) return false;
    Hash=BytesToHex(Digest,UE_ARRAY_COUNT(Digest)).ToLower();
    return true;
}
static bool ReadKitPak(const TSharedPtr<FJsonObject>& Root, const FString& Directory, const TCHAR* Key, FKitPak& P,bool bAuthenticated,FString& Error)
{
    const TSharedPtr<FJsonObject>* Row=nullptr;
    FString Id,ExpectedManifestHash;
    if (!Root->TryGetObjectField(Key,Row) || !Row || !*Row ||
        !(*Row)->TryGetStringField(TEXT("package_id"),Id) ||
        !(*Row)->TryGetNumberField(TEXT("version"),P.Expected.Version) ||
        !(*Row)->TryGetStringField(TEXT("sha256"),P.Expected.Sha256) ||
        !(*Row)->TryGetNumberField(TEXT("mount_order"),P.Expected.MountOrder) ||
        !(*Row)->TryGetStringField(TEXT("pak"),P.Pak) ||
        !(*Row)->TryGetStringField(TEXT("manifest_file"),P.ManifestFile) ||
        !(*Row)->TryGetStringField(TEXT("manifest_sha256"),ExpectedManifestHash)) return false;
    auto Resolve=[&](FString& File)
    {
        if (!FPaths::IsRelative(File) || File.Contains(TEXT("..")) || File.Contains(TEXT("\\")) || File.Contains(TEXT(":"))) return false;
        File=FPaths::ConvertRelativePathToFull(FPaths::Combine(Directory,File));
        FPaths::NormalizeFilename(File);return FPaths::IsUnderDirectory(File,Directory);
    };
    TArray<uint8> Manifest;
    FString ManifestHash;
    if (!Resolve(P.Pak) || !Resolve(P.ManifestFile) ||
        !FFileHelper::LoadFileToArray(Manifest,*P.ManifestFile) ||
        !ComputeManifestSha256(Manifest,ManifestHash) || ManifestHash!=ExpectedManifestHash) return false;
    // The exact hashed byte buffer supplies the installer decision.
    FFileHelper::BufferToString(P.Expected.ManifestJson,Manifest.GetData(),Manifest.Num());
    P.Expected.PackageId=FOGContentId(Id);
    if (!P.Expected.PackageId.IsValid()) return false;
    if (bAuthenticated)
    {
        FString DeliveryPath,ExpectedDeliveryHash,DeliveryHash,DeliveryJson;
        TArray<uint8> Delivery;
        if (!(*Row)->TryGetStringField(TEXT("delivery"),DeliveryPath) ||
            !(*Row)->TryGetStringField(TEXT("delivery_sha256"),ExpectedDeliveryHash) ||
            !Resolve(DeliveryPath) || IFileManager::Get().FileSize(*DeliveryPath)<=0 ||
            IFileManager::Get().FileSize(*DeliveryPath)>FOGAuthenticatedPackageDelivery::MaxEnvelopeCharacters ||
            !FFileHelper::LoadFileToArray(Delivery,*DeliveryPath) ||
            !ComputeManifestSha256(Delivery,DeliveryHash) || DeliveryHash!=ExpectedDeliveryHash) return false;
        FFileHelper::BufferToString(DeliveryJson,Delivery.GetData(),Delivery.Num());
        FOGTrustedOptionalPackageInstall Verified;
        if (!FOGAuthenticatedPackageDelivery::VerifyForInstalledApplication(DeliveryJson,Verified,Error) ||
            Verified.PackageId!=P.Expected.PackageId || Verified.Version!=P.Expected.Version ||
            !Verified.Sha256.Equals(P.Expected.Sha256,ESearchCase::CaseSensitive) ||
            !Verified.ManifestJson.Equals(P.Expected.ManifestJson,ESearchCase::CaseSensitive) ||
            Verified.MountOrder!=P.Expected.MountOrder) return false;
        P.Expected=MoveTemp(Verified);
    }
    return true;
}
struct FKitRuntime
{
    FString Root=FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(),
        TEXT("Automation/NoWorldKit"),FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    FOGSQLiteWorldStore Store;
    FOGLocallyInstalledPackageProvider Provider{FPaths::Combine(Root,TEXT("Authority"))};
    TUniquePtr<FOGOptionalPackageHost> Host;
    bool Open(FString& Error)
    {
        IFileManager::Get().MakeDirectory(*Root,true);
        if (!Store.Open(FPaths::Combine(Root,TEXT("world.db")),Error)) return false;
        Host=MakeUnique<FOGOptionalPackageHost>(Store,Provider.MakeCallbacks(Store));return true;
    }
    bool Install(const FKitPak& P,FString& Error)
    {
        FString Uri;
        return Host->RetireInactive(P.Expected.PackageId,Error) &&
            Provider.InstallVerifiedPak(Store,P.Expected,P.Pak,Uri,Error);
    }
    bool Deactivate(const FKitPak& P,FString& Error)
    {
        if (!Host->Deactivate(P.Expected.PackageId,Error)) return false;
        if (!Host->RetireInactive(P.Expected.PackageId,Error))
        { CollectGarbage(RF_NoFlags); if (!Host->RetireInactive(P.Expected.PackageId,Error)) return false; }
        return true;
    }
    bool Restore(const FKitPak& P,FString& Error)
    {
        FString Uri;
        return Host->RetireInactive(P.Expected.PackageId,Error) &&
            Provider.RestoreVerifiedRevision(Store,P.Expected,Uri,Error);
    }
    bool IsExactActive(const FKitPak& P,FString& Error)
    {
        bool Found=false;FOGContentPackageRecord R;
        return Store.TryReadContentPackageRecord(P.Expected.PackageId,Found,R,Error) && Found &&
            R.bActivated && R.Version==P.Expected.Version &&
            R.ContentHash.Equals(TEXT("sha256:")+P.Expected.Sha256,ESearchCase::IgnoreCase) &&
            R.ManifestJson==P.Expected.ManifestJson;
    }
};
// Retain a failed test fixture until isolated process exit instead of destroying
// a host that may still own mounted content. Never execute in a user session. Use a target-compatible disposable Development test process.
static FKitRuntime* RetainedOnFailure=nullptr;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FNoWorldKitRealPakIndependentRevisions,
    "OfflineGame.Kit.RealPak.IndependentRevisions",
    EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FNoWorldKitRealPakIndependentRevisions::RunTest(const FString&)
{
    if (RetainedOnFailure) { AddError(TEXT("Previous failure retained native residency; restart isolated process.")); return false; }
    FString Scenario,Json,Error,IdentityText,VersionText,Map1,Map2,ScenarioHash,ExpectedApk,ApkBefore,ApkAfter;
    TArray<uint8> ScenarioBytes;
    int32 ScenarioVersion=0;
    TSharedPtr<FJsonObject> Root;
    if (!FParse::Value(FCommandLine::Get(),TEXT("NoWorldKitScenario="),Scenario) || FPaths::IsRelative(Scenario) ||
        !FFileHelper::LoadFileToArray(ScenarioBytes,*Scenario) ||
        !ComputeManifestSha256(ScenarioBytes,ScenarioHash))
    { AddError(TEXT("No valid explicitly supplied real-artifact scenario bytes."));return false; }
    FFileHelper::BufferToString(Json,ScenarioBytes.GetData(),ScenarioBytes.Num());
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) || !Root ||
        !Root->TryGetNumberField(TEXT("scenario_version"),ScenarioVersion) || (ScenarioVersion!=2 && ScenarioVersion!=3) ||
        !Root->TryGetStringField(TEXT("identity_id"),IdentityText) || !Root->TryGetStringField(TEXT("version_id"),VersionText) ||
        !Root->TryGetStringField(TEXT("map_v1"),Map1) || !Root->TryGetStringField(TEXT("map_v2"),Map2))
    { AddError(TEXT("No valid explicitly supplied real-artifact scenario."));return false; }
    const bool bAuthenticated=ScenarioVersion==3;
    if (bAuthenticated && (!Root->TryGetStringField(TEXT("base_apk_sha256"),ExpectedApk) ||
        !FOGAuthenticatedPackageDelivery::MeasureInstalledApplicationSha256(ApkBefore,Error) ||
        !ApkBefore.Equals(ExpectedApk,ESearchCase::CaseSensitive)))
    { AddError(TEXT("Signed scenario does not match actual standalone installed Android APK: ")+Error);return false; }
    if (!bAuthenticated)
        AddInfo(TEXT("LEGACY_UNSIGNED_TRUSTED_FIXTURE_ONLY; not authenticated same-APK qualification."));
    const FString Directory=FPaths::GetPath(Scenario);
    FKitPak S,C1,C2,W1,W2;
    if (!ReadKitPak(Root,Directory,TEXT("shared"),S,bAuthenticated,Error) || !ReadKitPak(Root,Directory,TEXT("character_v1"),C1,bAuthenticated,Error) ||
        !ReadKitPak(Root,Directory,TEXT("character_v2"),C2,bAuthenticated,Error) || !ReadKitPak(Root,Directory,TEXT("territory_v1"),W1,bAuthenticated,Error) ||
        !ReadKitPak(Root,Directory,TEXT("territory_v2"),W2,bAuthenticated,Error) || C1.Expected.PackageId!=C2.Expected.PackageId ||
        W1.Expected.PackageId!=W2.Expected.PackageId || S.Expected.PackageId==C1.Expected.PackageId ||
        S.Expected.PackageId==W1.Expected.PackageId || C1.Expected.PackageId==W1.Expected.PackageId ||
        C1.Expected.Version>=C2.Expected.Version || W1.Expected.Version>=W2.Expected.Version)
    { AddError(TEXT("Invalid independent package scenario: ")+Error);return false; }
    const FOGContentId Identity(IdentityText),Version(VersionText);
    if (!Identity.IsValid() || !Version.IsValid()) return false;
    TUniquePtr<FKitRuntime> R=MakeUnique<FKitRuntime>();
    if (!R->Open(Error)) { AddError(Error);return false; }
    AddInfo(TEXT("Disposable native DB and receipts: ")+R->Root);
    FGuid CharacterLease,WorldLease;
    auto Step=[&](const TCHAR* Name,bool b)
    { if (!b) AddError(FString(Name)+TEXT(": ")+Error);return b; };
    auto SnapshotHashes=MakeShared<FJsonObject>();
    auto Snapshot=[&](const TCHAR* Name)
    {
        // Only the signed Android scenario emits same-APK custody evidence.
        // Capture the isolated canonical DB at the exact install/rollback boundaries.
        if (!bAuthenticated) return true;
        const FString File=FPaths::Combine(R->Root,FString(Name)+TEXT(".db"));
        FString Hash;
        if (IFileManager::Get().FileExists(*File) || !R->Store.BackupTo(File,Error) ||
            !FOGLocallyInstalledPackageProvider::HashFileSha256(File,Hash,Error)) return false;
        SnapshotHashes->SetStringField(Name,Hash);
        return true;
    };
    auto ExactCharacter=[&](const FKitPak& Pak)
    {
        auto* L=UOGDefinitionLibrary::Get();if (!L) return false;
        auto* Visual=Cast<UOGGate12CharacterVisualCatalog>(L->Resolve(TEXT("character_visual"),Version));
        auto* Appearance=Cast<UOGCharacterAppearanceDefinition>(L->Resolve(TEXT("appearance"),Version));
        const auto* Kit=UOGCharacterGameplayDefinition::Find(Identity,Version,Error);
        auto* Gameplay=L->Resolve(TEXT("character"),Version);
        const auto Owns=[&](FName System,UDataAsset* Expected)
        {
            if (!Expected) return false;
            auto Evidence=L->AcquireConsumer(System,Version,Expected,R->Host.Get(),Error);
            TArray<FOGContentPackageRecord> Closure;
            // Host closure is dependency-first. The final row is the actual
            // registry owner, not a package borrowed as a dependency.
            return Evidence && Evidence->DescribeClosure(Closure,Error) && !Closure.IsEmpty() &&
                Closure.Last().PackageId==Pak.Expected.PackageId &&
                Closure.Last().Version==Pak.Expected.Version &&
                Closure.Last().ContentHash.Equals(TEXT("sha256:")+Pak.Expected.Sha256,ESearchCase::CaseSensitive) &&
                Closure.Last().ManifestJson.Equals(Pak.Expected.ManifestJson,ESearchCase::CaseSensitive);
        };
        const auto* Runtime=UOGGate12CharacterVisualCatalog::GetRuntimeCatalog();
        const auto* Resolved=Runtime?Runtime->FindExact(Identity,Version):nullptr;
        return Resolved && Resolved->IdentityId==Identity && Resolved->VersionId==Version && Visual && Visual->Entries.Num()==1 && Visual->Entries[0].IdentityId==Identity &&
            Visual->Entries[0].VersionId==Version && Appearance && Appearance->IdentityId==Identity &&
            Appearance->VersionId==Version && Appearance->ValidateContract(Error) && Kit && Gameplay==Kit &&
            Owns(TEXT("character_visual"),Visual) && Owns(TEXT("appearance"),Appearance) &&
            Owns(TEXT("character"),Gameplay);
    };
    constexpr int64 MapReleaseTick=10;
    auto CheckAuthoredMapGrant=[&](const FKitPak& Pak,const FString& Path,bool bAllowFixtureActivation)
    {
        TArray<FOGPackagedWorldRegion> Regions;
        FOGContentId ReleaseId;
        if (!FOGWorldRegionManifest::Parse(Pak.Expected.ManifestJson,Regions,Error,&ReleaseId) ||
            Regions.Num()!=1 || !Regions[0].Level.ToString().Equals(Path,ESearchCase::CaseSensitive))
        { if (Error.IsEmpty()) Error=TEXT("Fixture map is not the exact authenticated manifest declaration."); return false; }
        if (!ReleaseId.IsValid()) return true; // Older unbound real scenarios still qualify as before.
        FOGContentPackageRecord Record;
        bool bFound=false;
        if (!R->Store.TryReadContentPackageRecord(Pak.Expected.PackageId,bFound,Record,Error) ||
            !bFound || !R->Host->AuthenticateExternalDeclaration(Record,Error)) return false;
        constexpr int64 ReleaseTick=MapReleaseTick;
        if (!FOGWorldRegionManifest::IsPlayerVisible(Record,R->Store,R->Host.Get(),ReleaseTick))
        {
            if (!bAllowFixtureActivation || Record.bActivated || R->Host->IsMounted(Pak.Expected.PackageId) ||
                FOGWorldRegionManifest::IsPlayerVisible(Record,R->Store,R->Host.Get(),ReleaseTick-1))
            { Error=TEXT("Opted-in native map is not an opaque installed revision, or its previous grant was lost."); return false; }
            FGuid Unreleased;
            FString Failure;
            const bool bBlocked=!R->Host->Acquire(Pak.Expected.PackageId,Unreleased,Failure,MapReleaseTick-1);
            if (Unreleased.IsValid()) R->Host->Release(Unreleased,Failure);
            if (!bBlocked || R->Host->IsMounted(Pak.Expected.PackageId))
            { Error=TEXT("The installed map entered native residency before its exact Director grant."); return false; }
            // Grant only in the disposable fixture, via the actual opted-in
            // Director content ID, never by editing a release row directly.
            FOGWorldDirectorService Director(R->Store);
            FOGWorldDirectorScheduleRequest Request;
            Request.ContentId=ReleaseId; Request.EligibleSinceWorldTick=1;
            Request.EarliestStartWorldTick=ReleaseTick; Request.LatestStartWorldTick=ReleaseTick;
            Request.DecisionProvenanceJson=FString::Printf(
                TEXT("{\"audit_reason\":\"isolated real Pak scenario\",\"world_state_inputs\":{},\"package_versions\":{\"%s\":%d}}"),
                *Pak.Expected.PackageId.ToString(),Pak.Expected.Version);
            FOGWorldDirectorScheduleRecord Schedule;
            if (!Director.ScheduleEligibleContent(Request,Schedule,Error) ||
                !Director.ActivateDueContent(Schedule.ScheduleId,ReleaseTick,Error)) return false;
        }
        const bool bAllowed=FOGWorldRegionManifest::IsPlayerVisible(Record,R->Store,R->Host.Get(),ReleaseTick) &&
            !FOGWorldRegionManifest::IsPlayerVisible(Record,R->Store,R->Host.Get(),ReleaseTick-1) &&
            !R->Host->IsMounted(Pak.Expected.PackageId);
        if (!bAllowed) Error=TEXT("Committed first release must reveal only the exact revision without mounting it.");
        return bAllowed;
    };
    auto CheckMap=[&](const FString& Path)
    {
        // Exact asset access and UWorld load only; NOT actual gameplay level streaming.
        const FSoftObjectPath Soft(Path);
        return R->Host->ValidateAssetAccess(WorldLease,Soft,Error) && Cast<UWorld>(Soft.TryLoad())!=nullptr;
    };
    bool Ok=[&]()
    {
        auto& H=*R->Host;
        if (!Step(TEXT("Install shared"),R->Install(S,Error)) || !Step(TEXT("Install character v1"),R->Install(C1,Error))) return false;
        // The native receipt's exact manifest installs the dependency graph.
        // Never inject a second canonical edge from test-owned metadata.
        if (!Step(TEXT("Acquire character v1"),H.Acquire(C1.Expected.PackageId,CharacterLease,Error)) ||
            !Step(TEXT("Shared dependency actually mounted"),H.IsMounted(S.Expected.PackageId)) ||
            !Step(TEXT("Exact native character v1"),ExactCharacter(C1)) ||
            !Step(TEXT("World not required by character"),!H.IsMounted(W1.Expected.PackageId))) return false;
        if (!Step(TEXT("Install independent territory"),R->Install(W1,Error)) ||
            !Step(TEXT("Qualify authored territory v1 grant"),CheckAuthoredMapGrant(W1,Map1,true)) ||
            !Step(TEXT("Acquire territory v1"),H.Acquire(W1.Expected.PackageId,WorldLease,Error,MapReleaseTick)) ||
            !Step(TEXT("Exact cooked map v1"),CheckMap(Map1))) return false;
        if (!Step(TEXT("Reject leased replacement"),!R->Install(C2,Error)) ||
            !Step(TEXT("Reject leased unmount"),!H.Unmount(C1.Expected.PackageId,Error))) return false;
        if (!Step(TEXT("Release char v1"),H.Release(CharacterLease,Error))) return false;CharacterLease.Invalidate();
        if (!Step(TEXT("Deactivate char v1"),R->Deactivate(C1,Error)) ||
            !Step(TEXT("Capture character-update before"),Snapshot(TEXT("character-update-before"))) ||
            !Step(TEXT("Install char v2"),R->Install(C2,Error)) ||
            !Step(TEXT("Capture character-update after"),Snapshot(TEXT("character-update-after"))) ||
            !Step(TEXT("Acquire char v2"),H.Acquire(C2.Expected.PackageId,CharacterLease,Error)) ||
            !Step(TEXT("Exact native character v2"),ExactCharacter(C2)) ||
            !Step(TEXT("Territory v1 unchanged"),R->IsExactActive(W1,Error))) return false;
        if (!Step(TEXT("Release territory v1"),H.Release(WorldLease,Error))) return false;WorldLease.Invalidate();
        if (!Step(TEXT("Deactivate territory v1"),R->Deactivate(W1,Error)) ||
            !Step(TEXT("Capture territory-update before"),Snapshot(TEXT("territory-update-before"))) ||
            !Step(TEXT("Install territory v2"),R->Install(W2,Error)) ||
            !Step(TEXT("Capture territory-update after"),Snapshot(TEXT("territory-update-after"))) ||
            !Step(TEXT("Qualify authored territory v2 grant"),CheckAuthoredMapGrant(W2,Map2,true)) ||
            !Step(TEXT("Acquire territory v2"),H.Acquire(W2.Expected.PackageId,WorldLease,Error,MapReleaseTick)) ||
            !Step(TEXT("Exact cooked map v2"),CheckMap(Map2)) ||
            !Step(TEXT("Character v2 unchanged"),R->IsExactActive(C2,Error))) return false;
        if (!Step(TEXT("Release char v2"),H.Release(CharacterLease,Error))) return false;CharacterLease.Invalidate();
        if (!Step(TEXT("Deactivate char v2"),R->Deactivate(C2,Error))) return false;
        FKitPak Bad=C1;Bad.Expected.Sha256=FString::ChrN(64,TEXT('0'));
        if (!Step(TEXT("Reject bad rollback bytes"),!R->Install(Bad,Error)) ||
            !Step(TEXT("Capture character-rollback before"),Snapshot(TEXT("character-rollback-before"))) ||
            !Step(TEXT("Restore retained trusted char v1"),R->Restore(C1,Error)) ||
            !Step(TEXT("Capture character-rollback after"),Snapshot(TEXT("character-rollback-after"))) ||
            !Step(TEXT("Acquire restored char v1"),H.Acquire(C1.Expected.PackageId,CharacterLease,Error)) ||
            !Step(TEXT("Exact char rollback"),ExactCharacter(C1) && R->IsExactActive(C1,Error)) ||
            !Step(TEXT("Territory v2 still unchanged"),R->IsExactActive(W2,Error))) return false;
        if (!Step(TEXT("Release territory v2"),H.Release(WorldLease,Error))) return false;WorldLease.Invalidate();
        if (!Step(TEXT("Deactivate territory v2"),R->Deactivate(W2,Error)) ||
            !Step(TEXT("Capture territory-rollback before"),Snapshot(TEXT("territory-rollback-before"))) ||
            !Step(TEXT("Restore retained trusted territory v1"),R->Restore(W1,Error)) ||
            !Step(TEXT("Capture territory-rollback after"),Snapshot(TEXT("territory-rollback-after"))) ||
            !Step(TEXT("Retained authored release remains causal"),CheckAuthoredMapGrant(W1,Map1,false)) ||
            !Step(TEXT("Acquire restored territory v1"),H.Acquire(W1.Expected.PackageId,WorldLease,Error,MapReleaseTick)) ||
            !Step(TEXT("Exact territory rollback"),CheckMap(Map1) && R->IsExactActive(W1,Error))) return false;
        return true;
    }();
    if (CharacterLease.IsValid() && !R->Host->Release(CharacterLease,Error)) Ok=false;
    if (WorldLease.IsValid() && !R->Host->Release(WorldLease,Error)) Ok=false;
    if (!R->Host->UnmountAll(Error))
    { CollectGarbage(RF_NoFlags); if (!R->Host->UnmountAll(Error)) { AddError(TEXT("Native unload blocked; fixture retained: ")+Error);RetainedOnFailure=R.Release();return false; } }
    R->Store.Close(); // Leave disposable database and receipt/artifact evidence for inspection.
    if (Ok && bAuthenticated)
    {
        if (!FOGAuthenticatedPackageDelivery::MeasureInstalledApplicationSha256(ApkAfter,Error) ||
            !ApkAfter.Equals(ApkBefore,ESearchCase::CaseSensitive) || SnapshotHashes->Values.Num()!=8)
        { AddError(TEXT("Signed scenario failed final actual APK/snapshot custody check: ")+Error); return false; }
        auto Evidence=MakeShared<FJsonObject>();
        Evidence->SetStringField(TEXT("schema"),TEXT("noworld.signed-real-pak-native-run.v1"));
        Evidence->SetStringField(TEXT("scenario_sha256"),ScenarioHash);
        Evidence->SetStringField(TEXT("apk_before_sha256"),ApkBefore);
        Evidence->SetStringField(TEXT("apk_after_sha256"),ApkAfter);
        Evidence->SetObjectField(TEXT("snapshot_sha256"),SnapshotHashes);
        Evidence->SetStringField(TEXT("status"),TEXT("NATIVE_REAL_PAK_SIGNED_SCENARIO_PASS"));
        FString Body;
        const FString File=FPaths::Combine(R->Root,TEXT("signed-native-run.json"));
        if (IFileManager::Get().FileExists(*File) ||
            !FJsonSerializer::Serialize(Evidence,TJsonWriterFactory<>::Create(&Body)) ||
            !FFileHelper::SaveStringToFile(Body,*File,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
        { AddError(TEXT("Cannot publish unique signed native run evidence.")); return false; }
        AddInfo(TEXT("Signed native real-Pak evidence: ")+File);
    }
    return Ok;
}
#endif
