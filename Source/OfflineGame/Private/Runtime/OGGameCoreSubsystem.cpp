#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGEarnedKitBoundaryPreparation.h"
#include "Combat/OGNativeBattlefieldSubsystem.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Combat/OGCombatIntentKnowledge.h"
#include "Combat/OGGroundedTurnSelection.h"
#include "Combat/OGCanonicalRecurrenceEvidence.h"
#include "Intelligence/OGCombatCandidateEvaluation.h"
#include "Combat/OGTurnFormationPresets.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGGatheringDispatch.h"
#include "World/OGStartingRegionPresentation.h"
#include "World/OGDomainPowerExecution.h"
#include "World/OGFactionWarService.h"
#include "World/OGSovereigntyService.h"

#include "Combat/OGNativeCombatPassive.h"
#include "Combat/OGNativeCombatField.h"
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGCombatResourceDefinition.h"
#include "Content/OGDefinitionLibrary.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Characters/OGCharacterEffectiveKit.h"
#include "World/OGEquipmentGameplayService.h"
#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Effects/OGNativeCombatEffect.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Combat/OGWorldAbilityDefinition.h"
#include "Progression/OGCharacterDevelopmentService.h"
#include "World/OGOwnedEquipmentService.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"
#include "Runtime/OGAuthenticatedPackageDelivery.h"
#include "Runtime/OGAndroidPackageAccess.h"
#include "Runtime/OGAndroidStorageMove.h"
#include "Runtime/OGPackageManagerService.h"
#include "World/OGWorldRegionManifest.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGCombatActionJournal.h"

#if PLATFORM_ANDROID
#include "AndroidPermissionFunctionLibrary.h"
#include "Runtime/OGManagedCopySpace.h"
#endif

#include "Containers/Ticker.h"
#include "Diagnostics/OGDiagnosticsBundle.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Misc/DateTime.h"
#include "Misc/App.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "OfflineGame.h"
#include "Persistence/OGRecoveryCatalogService.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "Persistence/OGSnapshotService.h"
#include "Runtime/OGAndroidMediaVolumeBridge.h"
#include "Runtime/OGAndroidBackupDocumentBridge.h"
#include "Persistence/OGWorldBootstrap.h"

void UOGGameCoreSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    FOGPlayerProfileSettings Profile;
    FString ProfileError;
    if (FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(), Profile, ProfileError))
        RefreshPlayerTurnRules(Profile);
    FOGPlayerProfileSettingsService::OnSettingsChanged().AddUObject(this, &ThisClass::RefreshPlayerTurnRules);
    WorldCombatTickerHandle=FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this,&ThisClass::TickWorldCombat),0.05f);
    OGAndroidMediaVolumeBridge::Start();

    PerformanceTelemetry.Reset();
    Collection.InitializeDependency<UOGPresentationModeSubsystem>();
    if (UOGPresentationModeSubsystem* Modes = GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>())
    {
        Modes->OnPresentationModeChanged.AddDynamic(this, &UOGGameCoreSubsystem::HandlePresentationModeChanged);
    }

    // A technical commit throttle, never an authored calendar or simulation rate.
    CanonicalClockTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
        FTickerDelegate::CreateUObject(this, &UOGGameCoreSubsystem::TickCanonicalClock), 0.5f);

#if PLATFORM_ANDROID
    const FString NotificationPermission(TEXT("android.permission.POST_NOTIFICATIONS"));
    if (!UAndroidPermissionFunctionLibrary::CheckPermission(NotificationPermission))
    {
        TArray<FString> Permissions;
        Permissions.Add(NotificationPermission);
        UAndroidPermissionFunctionLibrary::AcquirePermissions(Permissions);
    }
#endif

    PerformanceTickerHandle =
        FTSTicker::GetCoreTicker().AddTicker(
            FTickerDelegate::CreateUObject(
                this,
                &UOGGameCoreSubsystem::TickPerformanceTelemetry));

    WillDeactivateHandle =
        FCoreDelegates::ApplicationWillDeactivateDelegate.AddUObject(
            this,
            &UOGGameCoreSubsystem::HandleApplicationWillDeactivate);
    HasReactivatedHandle =
        FCoreDelegates::ApplicationHasReactivatedDelegate.AddUObject(
            this,
            &UOGGameCoreSubsystem::HandleApplicationHasReactivated);
    WillEnterBackgroundHandle =
        FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(
            this,
            &UOGGameCoreSubsystem::HandleApplicationWillEnterBackground);
    HasEnteredForegroundHandle =
        FCoreDelegates::ApplicationHasEnteredForegroundDelegate.AddUObject(
            this,
            &UOGGameCoreSubsystem::HandleApplicationHasEnteredForeground);

    const FString DatabaseDirectory =
        FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("OfflineGame"));
    IFileManager::Get().MakeDirectory(*DatabaseDirectory, true);

    const FString DatabasePath =
        FPaths::Combine(DatabaseDirectory, TEXT("WorldState.db"));
    FString Error;
    if (!FOGRecoveryCatalogService::ResolveInterruptedWorldImport(DatabasePath,
            FPaths::Combine(DatabaseDirectory, TEXT("ImportRecovery")), false, Error))
    {
        UE_LOG(LogOfflineGame, Error, TEXT("World import recovery refused continuation: %s"), *Error);
        bCoreReady = false;
        return;
    }
    FOGWorldBootstrapResult BootstrapResult;
    if (!FOGWorldBootstrap::PrepareWorld(
            DatabasePath,
            BootstrapResult,
            Error,
            FPaths::Combine(DatabaseDirectory, TEXT("RecoveryCatalog.json"))))
    {
        UE_LOG(
            LogOfflineGame,
            Error,
            TEXT("Migration-safe world bootstrap refused continuation: %s"),
            *Error);
        bCoreReady = false;
        return;
    }

    const bool bExistingDatabase = BootstrapResult.bExistingDatabase;
    if (!bExistingDatabase && FOGRecoveryCatalogService::HasPriorWorldRecoveryEvidence(DatabaseDirectory))
    {
        UE_LOG(LogOfflineGame, Error,
            TEXT("The canonical World file is missing but protected recovery evidence remains. Recover or import before resuming."));
        bCoreReady = false;
        return;
    }

    WorldStore = MakeUnique<FOGSQLiteWorldStore>();
    const bool bOpened = bExistingDatabase
        ? WorldStore->OpenExisting(DatabasePath, Error)
        : WorldStore->Open(DatabasePath, Error);
    if (!bOpened)
    {
        UE_LOG(
            LogOfflineGame,
            Error,
            TEXT("Failed to initialize authoritative world database: %s"),
            *Error);
        WorldStore.Reset();
        bCoreReady = false;
        return;
    }

    // Current-schema bootstrap need not migrate, but that does not make
    // an existing save valid. Validate this live canonical connection before
    // clock catch-up, package activation, or other gameplay owners can write.
    FString ApplicationReport;
    if (bExistingDatabase && !WorldStore->RunApplicationValidation(ApplicationReport, Error))
    {
        UE_LOG(LogOfflineGame, Error, TEXT("Existing World failed application validation: %s"), *Error);
        WorldStore.Reset();
        bCoreReady = false;
        return;
    }

    if (!InitializeCanonicalClock(Error))
    {
        UE_LOG(LogOfflineGame, Error, TEXT("Canonical clock initialization failed: %s"), *Error);
        bCoreReady = false;
        return;
    }

    if (BootstrapResult.bMigrationPerformed)
    {
        UE_LOG(
            LogOfflineGame,
            Log,
            TEXT("World migration promoted safely. Recovery=%s Report=%s"),
            *BootstrapResult.RecoveryDatabasePath,
            *BootstrapResult.MigrationReportPath);
    }

    if (bExistingDatabase)
    {
        if (!FlushCanonicalClockBoundary(Error))
        {
            UE_LOG(LogOfflineGame, Error, TEXT("Clock boundary failed before automatic snapshot: %s"), *Error);
            bCoreReady = false;
            return;
        }
        FString SnapshotPath;
        FString SnapshotError;
        const FString SnapshotDirectory =
            FPaths::Combine(DatabaseDirectory, TEXT("Snapshots"));

        const FString RecoveryCatalogPath =
            FPaths::Combine(
                DatabaseDirectory,
                TEXT("RecoveryCatalog.json"));

        if (!FOGSnapshotService::CreateRotatingSnapshot(
                *WorldStore,
                SnapshotDirectory,
                3,
                RecoveryCatalogPath,
                TEXT("offlinegame:canonical_world"),
                FApp::GetBuildVersion(),
                SnapshotPath,
                SnapshotError))
        {
            UE_LOG(
                LogOfflineGame,
                Warning,
                TEXT("Automatic recovery snapshot failed: %s"),
                *SnapshotError);
        }
    }

    UE_LOG(
        LogOfflineGame,
        Log,
        TEXT("Authoritative game core initialized with schema version %d."),
        WorldStore->GetSchemaVersion(Error));
}

namespace
{
int64 CanonicalUtcMilliseconds()
{
    const FDateTime Now = FDateTime::UtcNow();
    return Now.ToUnixTimestamp() * 1000 + Now.GetMillisecond();
}
}

bool UOGGameCoreSubsystem::InitializeCanonicalClock(FString& OutError)
{
    if (!ReleaseCanonicalRuntime(&OutError)) return false;
    if (!WorldStore || !WorldStore->IsOpen())
    {
        OutError = TEXT("Cannot initialize canonical clock without an open world store.");
        return false;
    }
    FOGCanonicalClockPolicy Policy;
    if (!FOGCanonicalClockPolicy::LoadJsonFile(
            FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Data"), TEXT("FoundationClockPolicy.json")),
            Policy, OutError))
    {
        return false;
    }
    CanonicalClock = MakeUnique<FOGCanonicalClockRuntime>(*WorldStore);
    if (!CanonicalClock->LoadOrCreate(Policy, CanonicalUtcMilliseconds(), OutError))
    {
        ReleaseCanonicalRuntime();
        return false;
    }
    StrategicRuntime = MakeUnique<FOGFoundationStrategicRuntime>(*WorldStore);
    if (bOptionalPackageHostConfigured)
    {
        OptionalPackageHost = MakeUnique<FOGOptionalPackageHost>(*WorldStore, OptionalPackageCallbacks,
            [this] { return GetCanonicalWorldTick(); });
    }
    else
    {
        // Store authority is ready; configure residency before bCoreReady exposes
        // optional character and interaction presentation to ordinary consumers.
        InstalledPackageProvider = MakeShared<FOGLocallyInstalledPackageProvider>();
        if (!ConfigureOptionalPackageHost(InstalledPackageProvider->MakeCallbacks(*WorldStore), OutError))
        {
            ReleaseCanonicalRuntime();
            return false;
        }
    }
    // Definition publication must precede offline simulation and ordinary
    // gameplay consumers. Missing optional bytes preserve their saved history.
    if (!RestoreActivatedDefinitionPackages(OutError))
    {
        ReleaseCanonicalRuntime();
        return false;
    }
    // Recover released-but-not-yet-published bundles before due simulation.
    // Later due activations publish only after their entire root commit.
    bReleasedDefinitionPublicationPending=true;
    PublishReleasedDefinitionPackages();
    CanonicalClock->OnCommittedDirectorActivation = [this]
    {
        bReleasedDefinitionPublicationPending=true;
        PublishReleasedDefinitionPackages();
    };
    StrategicRuntime->RegisterClockResolvers(*CanonicalClock);
    if (!StrategicRuntime->RestoreProjectDeadlines(*CanonicalClock,OutError) ||
        !FOGGatheringDispatch::AttachClock(*WorldStore,*CanonicalClock,OutError))
    {
        ReleaseCanonicalRuntime();
        return false;
    }
    WorldStrategicRuntime=MakeUnique<FOGWorldStrategicRuntime>(*WorldStore,*CanonicalClock,OptionalPackageHost.Get(),
        MakeCharacterKitMutationBoundary());
    if (!WorldStrategicRuntime->Attach(OutError))
    {
        ReleaseCanonicalRuntime();
        return false;
    }
    if (const UOGPresentationModeSubsystem* Modes = GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>())
    {
        CanonicalClock->SetMode(Modes->GetMode() == EOGPresentationMode::Ruler
            ? EOGCanonicalClockMode::Ruler : EOGCanonicalClockMode::World);
    }
    CanonicalClock->SetPaused(GetWorld() && GetWorld()->IsPaused());
    bCanonicalClockNeedsCatchup = true;
    if (!CanonicalClock->CatchupOffline(CanonicalUtcMilliseconds(), OutError))
    {
        return false;
    }
    bCanonicalClockNeedsCatchup = false;
    CanonicalClock->ResetOnlineAnchor(FPlatformTime::Seconds());
    bCoreReady = true;
    BindWorldEventFeed();
    bReleasedDefinitionPublicationPending=true;
    PublishReleasedDefinitionPackages();
    return bCoreReady;
}

bool UOGGameCoreSubsystem::ConfigureOptionalPackageHost(
    FOGOptionalPackageHostCallbacks Callbacks, FString& OutError)
{
    OutError.Reset();
    if (!IsInGameThread() || !WorldStore || !WorldStore->IsOpen())
    {
        OutError = TEXT("Optional package authority needs the game thread and an open canonical store.");
        return false;
    }
    if (!Callbacks.UsesContainer || !Callbacks.ResolveContainer || !Callbacks.VerifyArtifact ||
        !Callbacks.CanTakeOwnership || !Callbacks.CanUnload)
    {
        OutError = TEXT("Optional package authority must provide trusted resolution, byte verification and safe residency callbacks.");
        return false;
    }
    // Existing loaders retain the host pointer. Reconfiguration is a lifetime boundary,
    // never a pointer swap beneath live character/interaction presentation.
    if (OptionalPackageHost)
    {
        OutError = TEXT("Optional package authority is already configured; release the canonical runtime before replacing it.");
        return false;
    }
    OptionalPackageCallbacks = MoveTemp(Callbacks);
    bOptionalPackageHostConfigured = true;
    OptionalPackageHost = MakeUnique<FOGOptionalPackageHost>(*WorldStore, OptionalPackageCallbacks,
            [this] { return GetCanonicalWorldTick(); });
    return true;
}

bool UOGGameCoreSubsystem::InstallVerifiedOptionalPackage(
    const FOGTrustedOptionalPackageInstall& Expected, const FString& SourcePak,
    FString& OutInstallUri, FString& OutError)
{
    OutInstallUri.Reset();
    OutError.Reset();
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen() ||
        !InstalledPackageProvider || !OptionalPackageHost)
    {
        OutError = TEXT("Trusted optional installation requires the ready project installation authority.");
        return false;
    }
    // The provider also rejects active or physically resident replacement.
    // Retire the entire affected closure through the owner of the actual mounts.
    if (!OptionalPackageHost->RetireInactive(Expected.PackageId,OutError)) return false;
    if (!InstalledPackageProvider->InstallVerifiedPak(
        *WorldStore, Expected, SourcePak, OutInstallUri, OutError)) return false;
    DefinitionPackageRestoreFailures.Remove(Expected.PackageId);
    bReleasedDefinitionPublicationPending=true;
    return true;
}

bool UOGGameCoreSubsystem::InstallAuthenticatedOptionalPackage(const FString& Envelope,const FString& SourcePak,
    FString& OutInstallUri,FString& OutError)
{
    OutInstallUri.Reset(); OutError.Reset();
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime)
    { OutError=TEXT("Content delivery requires a ready application."); return false; }
    FOGTrustedOptionalPackageInstall Expected;
    if (!FOGAuthenticatedPackageDelivery::VerifyForInstalledApplication(Envelope,Expected,OutError)) return false;
    if (WorldStore && InstalledPackageProvider && OptionalPackageHost)
    {
        if (!InstalledPackageProvider->ReconcileAuthenticatedDelivery(
            *WorldStore,Expected,SourcePak,OutInstallUri,OutError)) return false;
        // Acknowledging a verified prior commit does not change activation,
        // retire live consumers, or repeat the WorldStore publication.
        if (!OutInstallUri.IsEmpty()) return true;
    }
    return InstallVerifiedOptionalPackage(Expected,SourcePak,OutInstallUri,OutError);
}

bool UOGGameCoreSubsystem::RestoreVerifiedOptionalPackageRevision(const FOGTrustedOptionalPackageInstall& Expected,
    FString& Uri,FString& Error)
{
    Uri.Reset(); Error.Reset();
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore ||
        !WorldStore->IsOpen() || !InstalledPackageProvider || !OptionalPackageHost)
    { Error=TEXT("Retained revision restoration requires the ready native content authority."); return false; }
    if (!OptionalPackageHost->RetireInactive(Expected.PackageId,Error)) return false;
    if (!InstalledPackageProvider->RestoreVerifiedRevision(*WorldStore,Expected,Uri,Error)) return false;
    DefinitionPackageRestoreFailures.Remove(Expected.PackageId);
    bReleasedDefinitionPublicationPending=true;
    return true;
}

bool UOGGameCoreSubsystem::ListPlayerRetainedPackageRevisions(const FOGContentId& Id,
    TArray<FOGPlayerRetainedRevision>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore ||
        !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() || !OptionalPackageHost || !InstalledPackageProvider)
    { Error=TEXT("Native retained content authority is unavailable."); return false; }
    bool Found=false; FOGContentPackageRecord Current;
    const int64 Tick=GetCanonicalWorldTick();
    if (Tick<0 || !WorldStore->TryReadContentPackageRecord(Id,Found,Current,Error) || !Found || Current.bActivated ||
        !FOGWorldRegionManifest::IsPlayerVisible(Current,*WorldStore,OptionalPackageHost.Get(),Tick))
    { if (Error.IsEmpty()) Error=TEXT("Retained content requires an inactive discovered package."); return false; }
    TArray<FOGRetainedOptionalPackageRevision> Revisions;
    if (!InstalledPackageProvider->ListRetainedRevisions(Current,Revisions,Error)) return false;
    for (const auto& Revision:Revisions)
    {
        if (!FOGWorldRegionManifest::IsPlayerVisible(Revision.Record,*WorldStore,OptionalPackageHost.Get(),Tick)) continue;
        FOGPlayerRetainedRevision View;
        View.Version=Revision.Record.Version; View.ContentHash=Revision.Record.ContentHash;
        View.bFilePresent=Revision.bFilePresent;
        Out.Add(MoveTemp(View));
    }
    return true;
}

bool UOGGameCoreSubsystem::RestorePlayerRetainedPackageRevision(const FOGContentId& Id,
    const FOGPlayerRetainedRevision& Reviewed,FString& Error)
{
    TArray<FOGPlayerRetainedRevision> Visible;
    if (!ListPlayerRetainedPackageRevisions(Id,Visible,Error)) return false;
    if (!Reviewed.bFilePresent || !Visible.Contains(Reviewed))
    { Error=TEXT("The retained copy changed since it was reviewed."); return false; }
    bool Found=false; FOGContentPackageRecord Current;
    if (!WorldStore->TryReadContentPackageRecord(Id,Found,Current,Error) || !Found || Current.bActivated)
    { if (Error.IsEmpty()) Error=TEXT("The current content selection changed."); return false; }
    TArray<FOGRetainedOptionalPackageRevision> Native;
    if (!InstalledPackageProvider->ListRetainedRevisions(Current,Native,Error)) return false;
    const auto* Selected=Native.FindByPredicate([&](const auto& Revision)
    { return Revision.Record.Version==Reviewed.Version && Revision.Record.ContentHash==Reviewed.ContentHash && Revision.bFilePresent; });
    if (!Selected || !FOGWorldRegionManifest::IsPlayerVisible(Selected->Record,*WorldStore,OptionalPackageHost.Get(),GetCanonicalWorldTick()))
    { Error=TEXT("The retained copy is no longer available for selection."); return false; }
    // Existing restoration rechecks the exact native receipt, hashes the bytes,
    // validates cooked compatibility/dependencies, retires mounts, and commits
    // through the canonical package manager. Listing is never authorization.
    FString Uri;
    return RestoreVerifiedOptionalPackageRevision(Selected->Expected,Uri,Error);
}

bool UOGGameCoreSubsystem::ResolvePlayerRetainedRepair(const FOGContentId& Id,
    const FOGPlayerRetainedRevision& Reviewed,FOGTrustedOptionalPackageInstall& Out,FString& Error) const
{
    Out=FOGTrustedOptionalPackageInstall();
    TArray<FOGPlayerRetainedRevision> Visible;
    if (!ListPlayerRetainedPackageRevisions(Id,Visible,Error)) return false;
    const auto Matches=[&](const auto& R)
    { return R.Version==Reviewed.Version && R.ContentHash==Reviewed.ContentHash; };
    if (!Visible.ContainsByPredicate(Matches))
    { Error=TEXT("The retained revision is no longer available."); return false; }
    bool Found=false; FOGContentPackageRecord Current;
    if (!WorldStore->TryReadContentPackageRecord(Id,Found,Current,Error) || !Found || Current.bActivated)
    { if (Error.IsEmpty()) Error=TEXT("The current content selection changed."); return false; }
    TArray<FOGRetainedOptionalPackageRevision> Native;
    if (!InstalledPackageProvider->ListRetainedRevisions(Current,Native,Error)) return false;
    const auto* Selected=Native.FindByPredicate([&](const auto& R)
    { return R.Record.Version==Reviewed.Version && R.Record.ContentHash==Reviewed.ContentHash; });
    if (!Selected || !FOGWorldRegionManifest::IsPlayerVisible(Selected->Record,*WorldStore,
        OptionalPackageHost.Get(),GetCanonicalWorldTick()))
    { Error=TEXT("This revision lacks a currently visible native installation receipt."); return false; }
    // Never derive Expected from the selected file, its name, or the World database.
    Out=Selected->Expected;
    return true;
}

bool UOGGameCoreSubsystem::RepairPlayerRetainedPackageFile(const FOGContentId& Id,
    const FOGPlayerRetainedRevision& Reviewed,const FString& SourcePak,FString& Error)
{
    FOGTrustedOptionalPackageInstall Expected;
    if (!ResolvePlayerRetainedRepair(Id,Reviewed,Expected,Error)) return false;
    FString Uri;
    return InstallVerifiedOptionalPackage(Expected,SourcePak,Uri,Error);
}

bool UOGGameCoreSubsystem::RestoreActivatedDefinitionPackages(FString& Error, bool bRetryFailedOnly)
{
    Error.Reset();
    // Public gameplay clock is deliberately hidden until Core is ready;
    // recovery has its own loaded canonical clock and authenticated package host.
    const int64 RecoveryTick = CanonicalClock ? CanonicalClock->GetCanonicalWorldTick() : -1;
    if (!IsInGameThread() || !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() ||
        !OptionalPackageHost || RecoveryTick < 0 || bReleasingCanonicalRuntime)
    {
        Error = TEXT("Definition recovery requires the loaded canonical World at a committed boundary.");
        return false;
    }
    TArray<FOGContentPackageRecord> Packages;
    if (!WorldStore->ListContentPackageRecords(Packages,Error)) return false;
    const auto PreviousFailures = MoveTemp(DefinitionPackageRestoreFailures);
    DefinitionPackageRestoreFailures.Reset();
    Packages.Sort([](const FOGContentPackageRecord& A,const FOGContentPackageRecord& B)
    {return A.PackageId.ToString()<B.PackageId.ToString();});
    for (const auto& Package:Packages)
    {
        if ((bRetryFailedOnly && !PreviousFailures.Contains(Package.PackageId)) ||
            !Package.bActivated || Package.InstallUri.IsEmpty() || Package.InstallUri.StartsWith(TEXT("embedded:"))) continue;
        TSharedPtr<FJsonObject> Root;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Package.ManifestJson),Root) || !Root)
        {
            DefinitionPackageRestoreFailures.Add(Package.PackageId,TEXT("Activated package manifest is unreadable."));
            continue;
        }
        const TArray<TSharedPtr<FJsonValue>>* Bundles=nullptr;
        if (!Root->HasField(TEXT("definition_bundles"))) continue;
        if (!Root->TryGetArrayField(TEXT("definition_bundles"),Bundles) || !Bundles)
        {
            DefinitionPackageRestoreFailures.Add(Package.PackageId,TEXT("Activated definition bundle manifest is invalid."));
            continue;
        }
        if (Bundles->IsEmpty()) continue;
        FString Failure; FGuid Lease;
        if (!OptionalPackageHost->Acquire(Package.PackageId,Lease,Failure,RecoveryTick) ||
            !OptionalPackageHost->Release(Lease,Failure))
            DefinitionPackageRestoreFailures.Add(Package.PackageId,Failure);
    }
    for (const auto& Pair:DefinitionPackageRestoreFailures)
        UE_LOG(LogOfflineGame,Warning,TEXT("Optional definition publication unavailable for %s: %s"),
            *Pair.Key.ToString(),*Pair.Value);
    Error.Reset(); return true;
}

void UOGGameCoreSubsystem::PublishReleasedDefinitionPackages()
{
    if (!IsInGameThread() || !bReleasedDefinitionPublicationPending || bPublishingReleasedDefinitions ||
        bSubmittingNativeAction || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen() ||
        WorldStore->IsWriteTransactionActive() || !OptionalPackageHost || !CanonicalClock) return;
    TGuardValue<bool> Publishing(bPublishingReleasedDefinitions,true);
    const auto* OriginalStore=WorldStore.Get();
    const auto* OriginalHost=OptionalPackageHost.Get();
    const int64 Tick=CanonicalClock->GetCanonicalWorldTick();
    if (Tick<0) return;
    FString Error;
    TArray<FOGContentPackageRecord> Packages;
    if (!WorldStore->ListContentPackageRecords(Packages,Error)) return;
    bReleasedDefinitionPublicationPending=false;
    Packages.Sort([](const auto& A,const auto& B){return A.PackageId.ToString()<B.PackageId.ToString();});
    for (const auto& Snapshot:Packages)
    {
        if (bReleasingCanonicalRuntime || WorldStore.Get()!=OriginalStore ||
            OptionalPackageHost.Get()!=OriginalHost || !CanonicalClock ||
            CanonicalClock->GetCanonicalWorldTick()!=Tick) return;
        FOGContentPackageRecord Record; bool Found=false;
        if (!WorldStore->TryReadContentPackageRecord(Snapshot.PackageId,Found,Record,Error) ||
            !Found || Record.bActivated || !Record.bInstalled || !Record.bValidated ||
            Record.DownloadState!=TEXT("installed") || Record.InstallUri.IsEmpty() ||
            Record.InstallUri.StartsWith(TEXT("embedded:")) || Record.SealedState==TEXT("sealed")) continue;
        TArray<FOGPackagedWorldRegion> Regions;
        FOGContentId ReleaseId;
        if (!FOGWorldRegionManifest::Parse(Record.ManifestJson,Regions,Error,&ReleaseId) || !ReleaseId.IsValid()) continue;
        TSharedPtr<FJsonObject> Root;
        const TArray<TSharedPtr<FJsonValue>>* Bundles=nullptr;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Record.ManifestJson),Root) || !Root ||
            !Root->TryGetArrayField(TEXT("definition_bundles"),Bundles) || !Bundles || Bundles->IsEmpty()) continue;
        // Only a new exact authored release may publish automatically. Map-only
        // packages still mount lazily at actual entry. No imported row can
        // authorize a release, and this pass never clears a user cutoff.
        if (!OptionalPackageHost->AuthenticateExternalDeclaration(Record,Error) ||
            !FOGWorldRegionManifest::HasCommittedFirstRelease(*WorldStore,ReleaseId,Tick,Error)) continue;
        bool Suppressed=false; int64 DecisionTick=-1;
        if (!FOGPackageManagerService(*WorldStore).ReadUserActivationCutoff(Record.PackageId,Suppressed,DecisionTick,Error))
        { DefinitionPackageRestoreFailures.Add(Record.PackageId,Error); continue; }
        if (Suppressed) continue;
        FGuid Lease;
        if (!OptionalPackageHost->Acquire(Record.PackageId,Lease,Error,Tick) ||
            !OptionalPackageHost->Release(Lease,Error))
        { DefinitionPackageRestoreFailures.Add(Record.PackageId,Error); continue; }
        DefinitionPackageRestoreFailures.Remove(Record.PackageId);
    }
}

bool UOGGameCoreSubsystem::ActivateInstalledDefinitionPackage(const FOGContentId& Id,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !OptionalPackageHost)
    { Error=TEXT("Definition activation requires the ready canonical content host."); return false; }
#if PLATFORM_ANDROID
    const auto* Review=FOGAndroidPackageAccess::Current();
    if (!Review || !Review->Owns(*this,Id,FOGAndroidPackageAccess::EIntent::Activate))
    { Error=TEXT("Verify the selected content in Records before enabling it."); return false; }
#endif
    FGuid Lease;
    if (!OptionalPackageHost->AcquireForUser(Id,Lease,Error,GetCanonicalWorldTick()) || !OptionalPackageHost->Release(Lease,Error))
    { DefinitionPackageRestoreFailures.Add(Id,Error); return false; }
    DefinitionPackageRestoreFailures.Remove(Id);
    bReleasedDefinitionPublicationPending=true;
    return true;
}

bool UOGGameCoreSubsystem::DeactivateInstalledDefinitionPackage(const FOGContentId& Id,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !OptionalPackageHost)
    { Error=TEXT("Definition deactivation requires the ready canonical content host."); return false; }
    if (!OptionalPackageHost->DeactivateForUser(Id,Error,GetCanonicalWorldTick())) return false;
    DefinitionPackageRestoreFailures.Remove(Id);
    return true;
}

bool UOGGameCoreSubsystem::ResolveInstalledPackageFile(const FOGContentId& Id,FString& OutPath,FString& Error,
    FOGContentPackageRecord* OutVerifiedSource)
{
    OutPath.Reset(); Error.Reset();
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore ||
        !WorldStore->IsOpen() || !InstalledPackageProvider || !OptionalPackageHost)
    { Error=TEXT("Package file management requires the ready native installation authority."); return false; }
#if PLATFORM_ANDROID
    const auto* Review=FOGAndroidPackageAccess::Current();
    if (!FOGAndroidStorageMove::Current() &&
        (!Review || !Review->Owns(*this,Id,FOGAndroidPackageAccess::EIntent::Export)))
    { Error=TEXT("Choose the installed file in Records before managing it."); return false; }
#endif
    bool bFound=false;
    FOGContentPackageRecord Record;
    if (!WorldStore->TryReadContentPackageRecord(Id,bFound,Record,Error)) return false;
    if (!bFound || Record.bActivated)
    { Error=TEXT("Select a known inactive external package before managing its files."); return false; }
    if (!InstalledPackageProvider->ResolveVerifiedInstalledFile(*WorldStore,Record,OutPath,Error)) return false;
    if (OutVerifiedSource) *OutVerifiedSource=MoveTemp(Record);
    return true;
}

bool UOGGameCoreSubsystem::MoveInstalledPackageStorage(const FOGContentId& Id,const FString& DestinationRoot,
    FName DestinationStorageClass,FString& NewUri,FString& Error)
{
    NewUri.Reset(); Error.Reset();
#if PLATFORM_ANDROID
    auto* const Move=FOGAndroidStorageMove::Current();
    if (!Move)
    { Error=TEXT("Review the storage move before moving this content."); return false; }
#endif
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore ||
        !WorldStore->IsOpen() || !OptionalPackageHost)
    { Error=TEXT("Package storage changes require the ready canonical content host."); return false; }
    FString VerifiedPath;
    FOGContentPackageRecord Record;
    if (!ResolveInstalledPackageFile(Id,VerifiedPath,Error,&Record)) return false;
    const bool bManaged=DestinationStorageClass==FName(TEXT("managed_external"));
    const FString ApprovedRoot=FPaths::ConvertRelativePathToFull(FPaths::Combine(
        bManaged?FPaths::ProjectPersistentDownloadDir():FPaths::ProjectSavedDir(),TEXT("OfflineGame"),TEXT("Packages")));
    if (DestinationRoot.IsEmpty() || ApprovedRoot.IsEmpty() ||
        (!bManaged && DestinationStorageClass!=FName(TEXT("local_hot"))) ||
        !FPaths::IsSamePath(ApprovedRoot,FPaths::ConvertRelativePathToFull(DestinationRoot)))
    { Error=TEXT("Choose a managed package destination."); return false; }
    if (!OptionalPackageHost->RetireInactive(Id,Error)) return false;
    // Installers intentionally use content.pak for every artifact. Allocate a
    // package/revision-specific directory so independent artifacts cannot collide.
    const FString ArtifactKey=Id.ToString()+TEXT("|")+FString::FromInt(Record.Version)+TEXT("|")+Record.ContentHash;
    FString ArtifactRoot=FPaths::Combine(ApprovedRoot,TEXT("Artifacts"),FMD5::HashAnsiString(*ArtifactKey));
#if PLATFORM_ANDROID
    if (!Move->SelectRoot(Record,DestinationStorageClass,ArtifactRoot,Error)) return false;
#endif
    return FOGPackageManagerService(*WorldStore).MovePackageStorage(Id,ArtifactRoot,DestinationStorageClass,NewUri,Error,&Record);
}

bool UOGGameCoreSubsystem::ReleaseCanonicalRuntime(FString* OutError)
{
    if (bPublishingReleasedDefinitions)
    {
        if (OutError) *OutError=TEXT("Canonical runtime release waits for committed definition publication.");
        return false;
    }
    if (bSubmittingNativeAction)
    {
        if (OutError) *OutError=TEXT("Canonical runtime release waits for the current native action or recovery.");
        return false;
    }
    if (bCanonicalReleaseCallInProgress)
    {
        if (OutError) *OutError=TEXT("Canonical runtime release cannot reenter an active teardown.");
        return false;
    }
    TGuardValue<bool> ReleasingCall(bCanonicalReleaseCallInProgress,true);
    if (OwnedLuminousTurnBattle && WorldStore && WorldStore->IsOpen() && !IsNativeCombatHandoffPending())
    {
        FString CheckpointError;
        if (!CheckpointOwnedNativeEncounter(CheckpointError))
        {
            if (OutError) *OutError=CheckpointError;
            UE_LOG(LogOfflineGame,Error,TEXT("Canonical release retained until encounter checkpoint succeeds: %s"),*CheckpointError);
            return false;
        }
    }
    if (WorldStore && WorldStore->IsOpen())
    {
        FString SuspensionError;
        if (!FOGSystemicInteractionRuntime::SuspendActiveSessions(*WorldStore,GetCanonicalWorldTick(),SuspensionError))
        {
            if (OutError) *OutError=SuspensionError;
            UE_LOG(LogOfflineGame,Error,TEXT("Canonical release retained until interaction suspension succeeds: %s"),*SuspensionError);
            return false;
        }
    }
    bReleasingCanonicalRuntime = true;
    bCoreReady = false;
    // A pending handoff already owns a durable combat recovery record. Do not
    // overwrite it with unsettled physical placement; discard only the retained
    // staged presentation and notifications as this runtime is released.
    PendingNativeCombatPublication.Reset(); NativeCombatHandoffStatus.Reset();
    if (auto* Contact = StagedRulerCommand.Get()) Contact->CancelUncommittedTurnAction();
    StagedRulerCommand.Reset();
    ReleaseWorldEventFeed();
    // Clear causal entry context before consumers observe a world release.
    LastNativeBattleReceipt=LastNativeOpeningReceipt=FOGEntityId();
    LiveTurnSetupWitness.Reset();
    LastNativeBattleOutcome=FOGNativeBattleOutcome();
    bActiveNativeRecovery=false; bNativeRecoveryAwaitingWorld=false; bNativeRecoveryBodiesRestored=false; bNativeEncounterRestored=false;
    ActiveNativeRecoveryProvider=NAME_None; PendingNativeRecoveryRetry={};
    NativeWorldRecoveryPresentation=FOGWorldEncounterPresentationCheckpoint(); ActiveNativeRankRecovery.Reset(); NativeEncounterRecoveryStatus.Reset();
    NativeWorldCastRequests.Reset(); LastWorldCombatSeconds=-1; WorldCombatFractionalMilliseconds=0; WorldCombatClockWorld.Reset();
    CommittedNativeActionIds.Reset();
    LastNativeCombatEvent = FOGNativeCombatEventProvenance();
    OnCanonicalRuntimeReleasing.Broadcast();
    // Combat callbacks borrow live canonical Registry/WorldStore authority.
    OwnedLuminousTurnBattle.Reset();
    HistoricalCombatReplay.Reset();
    ActiveEncounterDefinitionConsumers.Reset();
    LastEarnedKitAttempt.Reset();
    TurnInspectionOwner.Reset();
    TurnInspectionBattleId = FOGEntityId();
    SetPlayerTurnAutoEnabled(false);
    ActiveCombatRulerId = FOGEntityId();
    WorldStrategicRuntime.Reset();
    // The release remains pending if any residency cannot be retired. Do not
    // resume the clock or expose a partially torn-down runtime in that state.
    if (OptionalPackageHost)
    {
        FString UnmountError;
        if (!OptionalPackageHost->UnmountAll(UnmountError))
        {
            if (OutError) *OutError = TEXT("Canonical store replacement refused: ") + UnmountError;
            UE_LOG(LogOfflineGame, Error, TEXT("Optional package residency retained: %s"), *UnmountError);
            return false;
        }
        OptionalPackageHost.Reset();
    }
    DefinitionPackageRestoreFailures.Reset();
    bReleasedDefinitionPublicationPending=false;
    if (InstalledPackageProvider)
    {
        // Callbacks borrow this provider. Clear them only after safe unmount and
        // recreate against the new store after import/recovery.
        OptionalPackageCallbacks = FOGOptionalPackageHostCallbacks();
        bOptionalPackageHostConfigured = false;
        InstalledPackageProvider.Reset();
    }
    StrategicRuntime.Reset();
    CanonicalClock.Reset();
    bLifecycleCheckpointPending = false;
    bCanonicalClockNeedsCatchup = false;
    bReleasingCanonicalRuntime = false;
    return true;
}

bool UOGGameCoreSubsystem::PumpCanonicalClock(FString& OutError)
{
    if (bPublishingReleasedDefinitions)
    {
        OutError=TEXT("Canonical clock cannot reenter committed definition publication.");
        return false;
    }
    if (bReleasingCanonicalRuntime)
    {
        bCoreReady = false;
        OutError = TEXT("Canonical runtime release is pending; simulation cannot resume before safe teardown.");
        return false;
    }
    if (!WorldStore || !WorldStore->IsOpen() || !CanonicalClock)
    {
        OutError = TEXT("Authoritative canonical clock is unavailable.");
        bCoreReady = false;
        return false;
    }
    // Retry pending publication before any new due simulation, even when
    // gameplay readiness is withheld after a failed catch-up.
    PublishReleasedDefinitionPackages();
    if (WorldStrategicRuntime && !WorldStrategicRuntime->Refresh(OutError))
    {
        bCoreReady=false;
        return false;
    }
    // Interaction action pacing and suspension of 3D presentation are not game pause.
    CanonicalClock->SetPaused(GetWorld() && GetWorld()->IsPaused());
    if (bCanonicalClockNeedsCatchup)
    {
        if (!CanonicalClock->CatchupOffline(CanonicalUtcMilliseconds(), OutError))
        {
            bCoreReady = false;
            return false;
        }
        bCanonicalClockNeedsCatchup = false;
        CanonicalClock->ResetOnlineAnchor(FPlatformTime::Seconds());
    }
    bCoreReady = CanonicalClock->PumpOnline(FPlatformTime::Seconds(), CanonicalUtcMilliseconds(), OutError);
    if (bCoreReady) BindWorldEventFeed();
    // A prior due root may have committed even if a later one failed.
    PublishReleasedDefinitionPackages();
    return bCoreReady;
}

bool UOGGameCoreSubsystem::ExecuteWorldStrategicCommand(const FOGWorldStrategicCommand& Command,
    FOGWorldStrategicCommandResult& OutResult,FString& OutError)
{
    OutResult={}; OutError.Reset();
    if (!IsInGameThread() || bReleasingCanonicalRuntime || bSubmittingNativeAction ||
        !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() || !WorldStrategicRuntime)
    { OutError=TEXT("Strategic commands require the ready native World session."); return false; }
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler() || !Session->BoundRulerId.IsValid())
    { OutError=TEXT("A stored Ruler must own the strategic command."); return false; }
    const auto Ruler=Session->BoundRulerId;
    const auto* CommandStore=GetWorldStore(); const auto* CommandRuntime=WorldStrategicRuntime.Get();
    if (!PumpCanonicalClock(OutError)) return false;
    if (bReleasingCanonicalRuntime || GetWorldStore()!=CommandStore || WorldStrategicRuntime.Get()!=CommandRuntime ||
        !IsValid(Session) || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=Ruler)
    { OutError=TEXT("The Ruler's canonical session changed before the strategic command."); return false; }
    if (!WorldStrategicRuntime->Execute(Ruler,Command,OutResult,OutError)) return false;
    FlushCommittedWorldEvents();
    return true;
}

bool UOGGameCoreSubsystem::FlushCanonicalClockBoundary(FString& OutError)
{
    if (bSubmittingNativeAction)
    { OutError=TEXT("Canonical clock boundary waits for the current native action or recovery."); return false; }
    if (!PumpCanonicalClock(OutError)) return false;
    bCoreReady = CanonicalClock->RecordBoundary(CanonicalUtcMilliseconds(), OutError);
    return bCoreReady;
}

bool UOGGameCoreSubsystem::TickCanonicalClock(float DeltaSeconds)
{
    if (!bReleasingCanonicalRuntime && !ApplicationLifecycle.IsSuspended() && CanonicalClock)
    {
        FString Error;
        if (!PumpCanonicalClock(Error))
        {
            UE_LOG(LogOfflineGame, Error, TEXT("Canonical clock pump failed: %s"), *Error);
        }
        else
        {
            // Retry an interrupted lifecycle checkpoint only on an active
            // application, after any pending offline catch-up has settled.
            if (bLifecycleCheckpointPending)
                bLifecycleCheckpointPending = !CheckpointForLifecycleBoundary(TEXT("active_lifecycle_retry"));
            if (const UOGPresentationModeSubsystem* Modes = GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>())
            {
                // Also reconcile a mode boundary whose prior pump failed and was retried.
                CanonicalClock->SetMode(Modes->GetMode() == EOGPresentationMode::Ruler
                    ? EOGCanonicalClockMode::Ruler : EOGCanonicalClockMode::World);
            }
        }
    }
    return true;
}

void UOGGameCoreSubsystem::HandlePresentationModeChanged(EOGPresentationMode NewMode)
{
    if (bReleasingCanonicalRuntime || !CanonicalClock) return;
    FString Error;
    // The previous runtime mode consumes its elapsed interval before applying the new rate.
    if (ApplicationLifecycle.IsSuspended())
    {
        CanonicalClock->SetMode(NewMode == EOGPresentationMode::Ruler
            ? EOGCanonicalClockMode::Ruler : EOGCanonicalClockMode::World);
        return;
    }
    if (!PumpCanonicalClock(Error))
    {
        UE_LOG(LogOfflineGame, Error, TEXT("Canonical clock mode pump failed: %s"), *Error);
        return;
    }
    CanonicalClock->SetMode(NewMode == EOGPresentationMode::Ruler
        ? EOGCanonicalClockMode::Ruler : EOGCanonicalClockMode::World);
    if (!CanonicalClock->RecordBoundary(CanonicalUtcMilliseconds(), Error))
    {
        bCoreReady = false;
        UE_LOG(LogOfflineGame, Error, TEXT("Canonical clock mode boundary failed: %s"), *Error);
    }
}

bool UOGGameCoreSubsystem::TickPerformanceTelemetry(
    float DeltaSeconds)
{
    if (ApplicationLifecycle.IsSuspended()) return true;
    // The first ticker sample can include suspended wall time. It is not a
    // rendered hitch and must not drive the active resource profile.
    if (bSkipNextPerformanceSample)
    {
        bSkipNextPerformanceSample = false;
        return true;
    }
    PerformanceTelemetry.RecordFrame(static_cast<double>(DeltaSeconds));
    return true;
}


bool UOGGameCoreSubsystem::CheckpointPlayerWorldState(FString& OutError)
{
    UWorld* World = GetWorld();
    if (!World)
    {
        return true;
    }

    if (WorldStore && WorldStore->IsOpen() &&
        !FOGSystemicInteractionRuntime::CheckpointActiveSessions(*WorldStore,GetCanonicalWorldTick(),OutError)) return false;

    // Only the locally possessed body owns the shared Ruler exploration
    // journal. Flush it before SQLite snapshots or the app goes to sleep.
    APlayerController* Player = World->GetFirstPlayerController();
    if (Player && Player->IsLocalController())
    {
        if (auto* Character = Cast<AOGWorldPrototypeCharacter>(Player->GetPawn()))
        {
            if (!Character->FlushR1ExplorationBeforePossession(OutError))
            {
                return false;
            }
        }
    }

    if (auto* Bodies = World->GetSubsystem<UOGWorldSimulationBodyRegistry>())
    {
        return Bodies->CheckpointControlledBodies(OutError);
    }
    return true;
}

void UOGGameCoreSubsystem::QueueAutomaticExternalBackup()
{
#if PLATFORM_ANDROID
    auto* Session = GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
    if (!Session || !Session->IsBoundToStoredRuler() || !WorldStore || !WorldStore->IsOpen() ||
        WorldStore->IsWriteTransactionActive() ||
        !FOGAndroidBackupDocumentBridge::ShouldQueueAutomaticBackup())
    {
        return;
    }

    const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("OfflineGame/AutoRecoveryStaging"));
    IFileManager& Files = IFileManager::Get();
    if (!Files.MakeDirectory(*Directory, true) && !Files.DirectoryExists(*Directory))
    {
        UE_LOG(LogOfflineGame, Warning, TEXT("Cannot prepare an automatic external recovery snapshot."));
        return;
    }
    const FString Name = FString::Printf(TEXT("NoWorld_Auto_%s_%s.db"),
        *FDateTime::UtcNow().ToString(TEXT("%Y%m%dT%H%M%SZ")),
        *FGuid::NewGuid().ToString(EGuidFormats::Digits));
    const FString Snapshot = FPaths::Combine(Directory, Name);
    FString Error,Token;
    bool bResumed=false;
    if (!FOGAndroidBackupDocumentBridge::ReserveAutomaticBackup(Snapshot,Name,Token,bResumed,Error))
    {
        UE_LOG(LogOfflineGame, Warning, TEXT("Automatic backup reservation unavailable: %s"), *Error);
        return;
    }
    if (bResumed) return;

    // Caller just checkpointed. Reserve a full image on the staging
    // volume; detached verification on the worker checks its own volume.
    FOGManagedCopySpace Space;
    const FString Live=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("OfflineGame"),TEXT("WorldState.db"));
    const int64 Bytes=Files.FileSize(*Live);
    if (Bytes<=0 || !Space.Reserve(Files.ConvertToAbsolutePathForExternalAppForWrite(*Directory),
            static_cast<uint64>(Bytes)))
    {
        FOGAndroidBackupDocumentBridge::RefuseAutomaticBackup(Token);
        UE_LOG(LogOfflineGame, Warning, TEXT("Automatic backup needs verified local storage headroom."));
        return;
    }
    int32 SchemaVersion = INDEX_NONE;
    if (!WorldStore->BackupTo(Snapshot, Error) ||
        !FOGAndroidBackupDocumentBridge::PinAutomaticBackup(Token,Error) ||
        !FOGSnapshotService::ValidateRecoveryImage(Snapshot, SchemaVersion, Error) ||
        !FOGAndroidBackupDocumentBridge::QueueAutomaticBackup(Snapshot,Name,Token,Error))
    {
        // A rejected or interrupted request must not unlink by path.
        FOGAndroidBackupDocumentBridge::RefuseAutomaticBackup(Token);
        UE_LOG(LogOfflineGame, Warning, TEXT("Automatic external backup could not start: %s"), *Error);
    }
#endif
}

bool UOGGameCoreSubsystem::CheckpointForLifecycleBoundary(
    const TCHAR* BoundaryName)
{
    if (bReleasingCanonicalRuntime) return true; // Canonical state is already quiesced for release.
    if (!WorldStore || !WorldStore->IsOpen())
    {
        return true; // No canonical connection has anything to checkpoint.
    }

    FString Error;
    if (!FlushCanonicalClockBoundary(Error))
    {
        UE_LOG(LogOfflineGame, Error, TEXT("Canonical clock failed at lifecycle boundary %s: %s"),
            BoundaryName ? BoundaryName : TEXT("unknown"), *Error);
        return false;
    }
    if (!CheckpointOwnedNativeEncounter(Error))
    {
        UE_LOG(LogOfflineGame,Error,TEXT("Encounter checkpoint failed at lifecycle boundary %s: %s"),
            BoundaryName ? BoundaryName : TEXT("unknown"),*Error);
        return false;
    }
    if (!CheckpointPlayerWorldState(Error))
    {
        UE_LOG(LogOfflineGame, Error, TEXT("Player World state checkpoint failed at lifecycle boundary %s: %s"),
            BoundaryName ? BoundaryName : TEXT("unknown"), *Error);
        return false;
    }
    if (!WorldStore->Checkpoint(Error))
    {
        UE_LOG(
            LogOfflineGame,
            Warning,
            TEXT("World database checkpoint failed at lifecycle boundary %s: %s"),
            BoundaryName ? BoundaryName : TEXT("unknown"),
            *Error);
        return false;
    }

    QueueAutomaticExternalBackup();

    UE_LOG(
        LogOfflineGame,
        Log,
        TEXT("World database checkpoint completed at lifecycle boundary %s."),
        BoundaryName ? BoundaryName : TEXT("unknown"));
    return true;
}

void UOGGameCoreSubsystem::VerifyCoreAfterResume(
    const TCHAR* BoundaryName)
{
    if (bReleasingCanonicalRuntime || ApplicationLifecycle.IsSuspended()) return;

    if (!WorldStore || !WorldStore->IsOpen())
    {
        bCoreReady = false;
        UE_LOG(
            LogOfflineGame,
            Error,
            TEXT("Authoritative game core was not open after lifecycle resume boundary %s."),
            BoundaryName ? BoundaryName : TEXT("unknown"));
        return;
    }

    bCanonicalClockNeedsCatchup = true;
    bReleasedDefinitionPublicationPending=true;
    // Returning after a legitimate install/restore should be able to repair
    // previously unavailable bytes even if an authored deadline held readiness.
    // Retry only already-activated failures and before the original due pass.
    if (OptionalPackageHost && CanonicalClock && !DefinitionPackageRestoreFailures.IsEmpty())
    {
        FString DefinitionError;
        if (!RestoreActivatedDefinitionPackages(DefinitionError, true))
            UE_LOG(LogOfflineGame, Warning, TEXT("Definition recovery on resume failed: %s"), *DefinitionError);
    }
    FString ClockError;
    if (!PumpCanonicalClock(ClockError))
    {
        UE_LOG(LogOfflineGame, Error, TEXT("Canonical clock resume failed at %s: %s"),
            BoundaryName ? BoundaryName : TEXT("unknown"), *ClockError);
        return;
    }
    UE_LOG(
        LogOfflineGame,
        Log,
        TEXT("Authoritative game core resumed without reinitialization at lifecycle boundary %s."),
        BoundaryName ? BoundaryName : TEXT("unknown"));
    if (bLifecycleCheckpointPending)
        bLifecycleCheckpointPending = !CheckpointForLifecycleBoundary(TEXT("interrupted_lifecycle_resume"));
#if PLATFORM_ANDROID
    else if (FOGAndroidBackupDocumentBridge::ShouldQueueAutomaticBackup())
        bLifecycleCheckpointPending = !CheckpointForLifecycleBoundary(TEXT("external_recovery_resume"));
#endif
}

void UOGGameCoreSubsystem::EnterApplicationSuspension(
    EOGApplicationSuspensionReason Reason,const TCHAR* BoundaryName)
{
    if (!ApplicationLifecycle.Enter(Reason)) return;
    bSkipNextPerformanceSample = true;
    bLifecycleCheckpointPending = !CheckpointForLifecycleBoundary(BoundaryName);
    // Canonical offline catch-up is handled by the existing authored policy.
    // Physical encounter time must never integrate the inactive interval.
    LastWorldCombatSeconds = -1;
}

void UOGGameCoreSubsystem::LeaveApplicationSuspension(
    EOGApplicationSuspensionReason Reason,const TCHAR* BoundaryName)
{
    if (!ApplicationLifecycle.Leave(Reason)) return;
    LastWorldCombatSeconds = -1;
    bSkipNextPerformanceSample = true;
    VerifyCoreAfterResume(BoundaryName);
}

void UOGGameCoreSubsystem::HandleApplicationWillDeactivate()
{
    EnterApplicationSuspension(EOGApplicationSuspensionReason::Deactivated,TEXT("will_deactivate"));
}

void UOGGameCoreSubsystem::HandleApplicationHasReactivated()
{
    LeaveApplicationSuspension(EOGApplicationSuspensionReason::Deactivated,TEXT("has_reactivated"));
}

void UOGGameCoreSubsystem::HandleApplicationWillEnterBackground()
{
    EnterApplicationSuspension(EOGApplicationSuspensionReason::Background,TEXT("will_enter_background"));
}

void UOGGameCoreSubsystem::HandleApplicationHasEnteredForeground()
{
    LeaveApplicationSuspension(EOGApplicationSuspensionReason::Background,TEXT("has_entered_foreground"));
}

bool UOGGameCoreSubsystem::GenerateDiagnosticsBundle(
    FString& OutBundlePath,
    FString& OutError)
{
    OutBundlePath.Reset();
    OutError.Reset();

    if (!WorldStore || !WorldStore->IsOpen())
    {
        OutError = TEXT("Authoritative game core is not ready.");
        return false;
    }
    if (!FlushCanonicalClockBoundary(OutError)) return false;

    const FString OutputDirectory =
        FPaths::Combine(
            FPaths::ProjectSavedDir(),
            TEXT("OfflineGame"),
            TEXT("Diagnostics"));

    return FOGDiagnosticsBundle::Write(
        *WorldStore,
        OutputDirectory,
        PerformanceTelemetry.Snapshot(),
        OutBundlePath,
        OutError);
}

bool UOGGameCoreSubsystem::PrepareCanonicalRecoveryCapture(FString& OutError)
{
    OutError.Reset();
    if (!WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() ||
        bCanonicalReleaseCallInProgress || bSubmittingNativeAction)
    {
        OutError = TEXT("Recovery capture requires an open, settled canonical World.");
        return false;
    }

    // A valid World may outlive a refused package or gameplay startup.
    // Back up its committed state without pumping a partial runtime.
    if (bCoreReady && !bReleasingCanonicalRuntime &&
        (!FlushCanonicalClockBoundary(OutError) ||
         !CheckpointOwnedNativeEncounter(OutError) ||
         !CheckpointPlayerWorldState(OutError)))
    {
        return false;
    }
    return WorldStore->Checkpoint(OutError);
}

bool UOGGameCoreSubsystem::CreateManualRecoverySnapshot(
    FString& OutSnapshotPath,
    FString& OutError)
{
    OutSnapshotPath.Reset();
    if (!PrepareCanonicalRecoveryCapture(OutError)) return false;
    return CreateSettledManualRecoverySnapshot(OutSnapshotPath, OutError);
}

bool UOGGameCoreSubsystem::CreateSettledManualRecoverySnapshot(
    FString& OutSnapshotPath, FString& OutError)
{
    if (!WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive())
    {
        OutError = TEXT("Recovery snapshot requires a settled canonical World.");
        return false;
    }

    const FString DatabaseDirectory =
        FPaths::Combine(
            FPaths::ProjectSavedDir(),
            TEXT("OfflineGame"));
    const FString SnapshotDirectory =
        FPaths::Combine(
            DatabaseDirectory,
            TEXT("ManualBackups"));
    const FString RecoveryCatalogPath =
        FPaths::Combine(
            DatabaseDirectory,
            TEXT("RecoveryCatalog.json"));

    return FOGSnapshotService::CreateRotatingSnapshot(
        *WorldStore,
        SnapshotDirectory,
        8,
        RecoveryCatalogPath,
        TEXT("offlinegame:canonical_world"),
        FApp::GetBuildVersion(),
        OutSnapshotPath,
        OutError);
}

bool UOGGameCoreSubsystem::ExportCanonicalWorldBackup(
    const FString& DestinationBackupPath,
    FString& OutBackupId,
    FString& OutError)
{
    OutBackupId.Reset();
    OutError.Reset();

    if (!PrepareCanonicalRecoveryCapture(OutError)) return false;

    const FString DatabaseDirectory =
        FPaths::Combine(
            FPaths::ProjectSavedDir(),
            TEXT("OfflineGame"));
    return FOGRecoveryCatalogService::ExportWorldBackup(
        FPaths::Combine(
            DatabaseDirectory,
            TEXT("WorldState.db")),
        DestinationBackupPath,
        FPaths::Combine(
            DatabaseDirectory,
            TEXT("RecoveryCatalog.json")),
        TEXT("offlinegame:canonical_world"),
        FApp::GetBuildVersion(),
        OutBackupId,
        OutError);
}

bool UOGGameCoreSubsystem::ImportCanonicalWorldBackup(
    const FString& SourceBackupPath,
    FString& OutPreservedWorldPath,
    FString& OutError,
    const FString& ExpectedSourceHash,
    bool* OutCanonicalReplacementCommitted)
{
    if (OutCanonicalReplacementCommitted) *OutCanonicalReplacementCommitted = false;
    OutPreservedWorldPath.Reset();
    OutError.Reset();

    const FString DatabaseDirectory =
        FPaths::Combine(
            FPaths::ProjectSavedDir(),
            TEXT("OfflineGame"));
    const FString DatabasePath =
        FPaths::Combine(
            DatabaseDirectory,
            TEXT("WorldState.db"));

    bool bRuntimeQuiesced = false;
    const auto QuiescePriorWorld = [&](bool& bPreserveUnreadableWorld, FString& OutError)
    {
        const bool bLiveRuntimeReady = bCoreReady && WorldStore && WorldStore->IsOpen();
        if (bLiveRuntimeReady &&
            (!FlushCanonicalClockBoundary(OutError) ||
             !CheckpointOwnedNativeEncounter(OutError) ||
             !CheckpointPlayerWorldState(OutError)))
        {
            return false;
        }

        if (WorldStore && WorldStore->IsOpen() && WorldStore->IsWriteTransactionActive())
        {
            OutError = TEXT("World import waits for the current canonical SQLite transaction.");
            return false;
        }

        if (!ReleaseCanonicalRuntime(&OutError)) return false;

        // A package/runtime startup failure can make Core unready while the
        // canonical SQLite World is still valid. Preserve that World as a normal
        // validated online backup, not merely a raw unreadable file set.
        bool bReadablePriorWorld = false;
        if (WorldStore && WorldStore->IsOpen())
        {
            FString Report;
            FString ValidationError;
            bReadablePriorWorld = WorldStore->RunApplicationValidation(Report, ValidationError);
            if (bReadablePriorWorld && !WorldStore->Checkpoint(OutError))
            {
                OutError = FString::Printf(TEXT("World checkpoint failed before import: %s"), *OutError);
                return false;
            }
        }

        if (WorldStore) WorldStore->Close();
        WorldStore.Reset();
        bCoreReady = false;
        bPreserveUnreadableWorld = !bReadablePriorWorld;
        bRuntimeQuiesced = true;
        return true;
    };

    bool bCanonicalWorldSafeToOpen = false;
    const bool bImported =
        FOGRecoveryCatalogService::ImportWorldBackup(
            SourceBackupPath,
            DatabasePath,
            FPaths::Combine(
                DatabaseDirectory,
                TEXT("ImportRecovery")),
            FPaths::Combine(
                DatabaseDirectory,
                TEXT("RecoveryCatalog.json")),
            TEXT("offlinegame:canonical_world"),
            FApp::GetBuildVersion(),
            OutPreservedWorldPath,
            OutError,
            false,
            &bCanonicalWorldSafeToOpen,
            ExpectedSourceHash,
            QuiescePriorWorld);

    if (OutCanonicalReplacementCommitted) *OutCanonicalReplacementCommitted = bImported;

    // A rejected staging image never borrowed or closed the live World.
    if (!bRuntimeQuiesced) return false;

    if (!bCanonicalWorldSafeToOpen)
    {
        // Do not open an unverified replacement or silently create a fresh
        // World after a failed recovery.
        return false;
    }
    WorldStore = MakeUnique<FOGSQLiteWorldStore>();
    FString ReopenError;
    if (!WorldStore->OpenExisting(
            DatabasePath,
            ReopenError))
    {
        WorldStore.Reset();
        bCoreReady = false;
        OutError = FString::Printf(
            TEXT("%s Reopen failed: %s"),
            *OutError,
            *ReopenError);
        return false;
    }

    FString ClockError;
    if (!InitializeCanonicalClock(ClockError))
    {
        OutError = FString::Printf(TEXT("%s Clock reload failed: %s"), *OutError, *ClockError);
        return false;
    }
    return bImported;
}

bool UOGGameCoreSubsystem::ClearCanonicalWorld(
    bool bDeleteBackups,
    FString& OutError,
    bool* OutPriorWorldRetired)
{
    return ClearCanonicalWorldInternal(bDeleteBackups,OutError,OutPriorWorldRetired,FOGEntityId(),nullptr);
}

bool UOGGameCoreSubsystem::ClearCanonicalWorldInternal(bool bDeleteBackups,FString& OutError,
    bool* OutPriorWorldRetired,const FOGEntityId& TerminalReceipt,FString* OutArchive)
{
    OutError.Reset();
    if (OutPriorWorldRetired) *OutPriorWorldRetired = false;

    if (!WorldStore || !WorldStore->IsOpen())
    {
        OutError = TEXT("Authoritative game core is not ready.");
        return false;
    }
    if (bCanonicalReleaseCallInProgress)
    { OutError=TEXT("Cannot clear the world while canonical teardown callbacks are executing."); return false; }
    const FString DatabaseDirectory =
        FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("OfflineGame"));
    const FString DatabasePath = FPaths::Combine(DatabaseDirectory, TEXT("WorldState.db"));
    if (FOGRecoveryCatalogService::HasInterruptedWorldImport(DatabasePath))
    {
        OutError = TEXT("Resolve the interrupted World import before clearing the canonical World.");
        return false;
    }
    if (!bReleasingCanonicalRuntime && bCoreReady &&
        (!FlushCanonicalClockBoundary(OutError) ||
         !CheckpointOwnedNativeEncounter(OutError) ||
         !CheckpointPlayerWorldState(OutError)))
    {
        return false;
    }

    const int64 RetainedTick=GetCanonicalWorldTick();
    // Teardown can itself settle the current encounter or record an
    // interaction's canonical exit. Preserve the final settled SQLite
    // image, not the live projection from before those callbacks.
    if (!ReleaseCanonicalRuntime(&OutError)) return false;

    const FString CatalogPath =
        FPaths::Combine(
            DatabaseDirectory,
            TEXT("RecoveryCatalog.json"));
    const FString BackupDirectory =
        FPaths::Combine(
            DatabaseDirectory,
            TEXT("ManualBackups"));

    FString CheckpointError;
    if (!WorldStore->Checkpoint(CheckpointError))
    {
        OutError = FString::Printf(
            TEXT("World checkpoint failed before clear: %s"),
            *CheckpointError);
        return false;
    }

    if (TerminalReceipt.IsValid())
    {
        FString Archive;
        if (bDeleteBackups || !PreserveTerminalHistory(TerminalReceipt,RetainedTick,Archive,OutError)) return false;
        if (OutArchive) *OutArchive=MoveTemp(Archive);
    }

    FString SafetySnapshot;
    if (!CreateSettledManualRecoverySnapshot(SafetySnapshot, OutError))
        return false; // Preserve the original Store and files for retry.
    WorldStore->Close();
    WorldStore.Reset();
    bCoreReady = false;

    if (!FOGRecoveryCatalogService::ClearWorld(
            DatabasePath,
            CatalogPath,
            BackupDirectory,
            bDeleteBackups,
            OutError,
            OutPriorWorldRetired))
    {
        if (FOGRecoveryCatalogService::HasInterruptedWorldImport(DatabasePath)) return false;
        WorldStore = MakeUnique<FOGSQLiteWorldStore>();
        FString ReopenError;
        bCoreReady =
            IFileManager::Get().FileExists(*DatabasePath) &&
            WorldStore->OpenExisting(DatabasePath, ReopenError);
        if (!bCoreReady)
        {
            WorldStore.Reset();
            OutError += FString::Printf(TEXT(" Reopen failed after clear refusal: %s"), *ReopenError);
        }
        else
        {
            FString ClockError;
            if (!InitializeCanonicalClock(ClockError))
                OutError += FString::Printf(TEXT(" Clock reload failed: %s"), *ClockError);
        }
        return false;
    }

    FOGWorldBootstrapResult BootstrapResult;
    if (!FOGWorldBootstrap::PrepareWorld(
            DatabasePath,
            BootstrapResult,
            OutError))
    {
        return false;
    }

    WorldStore = MakeUnique<FOGSQLiteWorldStore>();
    if (!WorldStore->Open(
            DatabasePath,
            OutError))
    {
        WorldStore.Reset();
        return false;
    }

    return InitializeCanonicalClock(OutError);
}

void UOGGameCoreSubsystem::Deinitialize()
{
    FOGPlayerProfileSettingsService::OnSettingsChanged().RemoveAll(this);
    if (!bReleasingCanonicalRuntime && WorldStore && WorldStore->IsOpen())
    {
        FString ClockError;
        if (!ApplicationLifecycle.IsSuspended() && !FlushCanonicalClockBoundary(ClockError))
            UE_LOG(LogOfflineGame, Error, TEXT("Canonical clock shutdown boundary failed: %s"), *ClockError);
        FString WorldStateError;
        if (!CheckpointPlayerWorldState(WorldStateError))
            UE_LOG(LogOfflineGame, Error, TEXT("Player World state shutdown boundary failed: %s"), *WorldStateError);
    }
    bCoreReady = false;
    if (UOGPresentationModeSubsystem* Modes = GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>())
        Modes->OnPresentationModeChanged.RemoveDynamic(this, &UOGGameCoreSubsystem::HandlePresentationModeChanged);
    if (CanonicalClockTickerHandle.IsValid())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(CanonicalClockTickerHandle);
        CanonicalClockTickerHandle = FTSTicker::FDelegateHandle();
    }
    const bool bReleasedCanonicalRuntime = ReleaseCanonicalRuntime();

    if (WillDeactivateHandle.IsValid())
    {
        FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(WillDeactivateHandle);
        WillDeactivateHandle.Reset();
    }
    if (HasReactivatedHandle.IsValid())
    {
        FCoreDelegates::ApplicationHasReactivatedDelegate.Remove(HasReactivatedHandle);
        HasReactivatedHandle.Reset();
    }
    if (WillEnterBackgroundHandle.IsValid())
    {
        FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(WillEnterBackgroundHandle);
        WillEnterBackgroundHandle.Reset();
    }
    if (HasEnteredForegroundHandle.IsValid())
    {
        FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Remove(HasEnteredForegroundHandle);
        HasEnteredForegroundHandle.Reset();
    }

    if (PerformanceTickerHandle.IsValid())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(
            PerformanceTickerHandle);
        PerformanceTickerHandle =
            FTSTicker::FDelegateHandle();
    }

    if (WorldStore && bReleasedCanonicalRuntime)
    {
        FString CheckpointError;
        if (!WorldStore->Checkpoint(CheckpointError))
        {
            UE_LOG(
                LogOfflineGame,
                Warning,
                TEXT("World database checkpoint failed during shutdown: %s"),
                *CheckpointError);
        }

        WorldStore->Close();
        WorldStore.Reset();
    }

    UE_LOG(LogOfflineGame, Log, TEXT("Authoritative game core subsystem deinitialized."));
    if (WorldCombatTickerHandle.IsValid()) { FTSTicker::GetCoreTicker().RemoveTicker(WorldCombatTickerHandle); WorldCombatTickerHandle.Reset(); }
    OGAndroidMediaVolumeBridge::Stop();
    Super::Deinitialize();
}

namespace
{
bool AdmitSharedNativeReferences(FOGTurnBattle& Battle,TArray<FOGContentId> Effects,
    TArray<FOGContentId> Fields,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    const FOGDefinitionResolver Resolve=[Library](FName System,const FOGContentId& Id)->UDataAsset*
    { return Library?Library->Resolve(System,Id):nullptr; };
    TMap<FOGContentId,const UOGNativeCombatEffect*> EffectSources;
    TMap<FOGContentId,const UOGNativeCombatFieldDefinition*> FieldSources;
    auto Collect=[&](const UOGReusableDefinition& Definition)
    {
        TArray<FOGDefinitionReference> Dependencies; Definition.CollectRequiredDefinitions(Dependencies);
        for (const auto& Ref:Dependencies)
            if (Ref.System==TEXT("effect")) Effects.AddUnique(Ref.Id);
            else if (Ref.System==UOGNativeCombatFieldDefinition::SystemId()) Fields.AddUnique(Ref.Id);
    };
    // Observational field/effect conditions may refer back to one another.
    // Resolve the complete finite source closure before registering any field,
    // without assigning an execution order to those references.
    int32 EffectIndex=0,FieldIndex=0;
    while (EffectIndex<Effects.Num() || FieldIndex<Fields.Num())
    {
        while (EffectIndex<Effects.Num())
        {
            const auto Id=Effects[EffectIndex++];
            if (EffectSources.Contains(Id)) continue;
            const auto* Asset=Cast<UOGNativeCombatEffect>(Resolve(TEXT("effect"),Id));
            if (!Asset || !Asset->ValidateDefinition(Error) || !Asset->ValidateResolvedReferences(Resolve,Error))
            { if (Error.IsEmpty()) Error=TEXT("Missing installed shared effect: ")+Id.ToString(); return false; }
            EffectSources.Add(Id,Asset); Collect(*Asset);
        }
        while (FieldIndex<Fields.Num())
        {
            const auto Id=Fields[FieldIndex++];
            if (FieldSources.Contains(Id)) continue;
            const auto* Asset=Cast<UOGNativeCombatFieldDefinition>(Resolve(UOGNativeCombatFieldDefinition::SystemId(),Id));
            if (!Asset || !Asset->ValidateDefinition(Error) || !Asset->ValidateResolvedReferences(Resolve,Error))
            { if (Error.IsEmpty()) Error=TEXT("Missing installed native field: ")+Id.ToString(); return false; }
            FieldSources.Add(Id,Asset); Collect(*Asset);
        }
    }
    for (const auto& Id:Effects)
        if (!Battle.RegisterNativeEffect(EffectSources.FindChecked(Id)->Specification,Error)) return false;
    for (const auto& Id:Fields)
        if (!Battle.RegisterNativeField(FieldSources.FindChecked(Id)->Specification,Error)) return false;
    return true;
}
bool AdmitSharedNativeEffects(FOGTurnBattle& Battle,const FOGNativeAbilityDefinition& Ability,FString& Error)
{
    TArray<FOGContentId> Effects,Fields;
    Ability.CollectMechanicalEffectReferences(Effects); Ability.CollectFieldReferences(Fields);
    return AdmitSharedNativeReferences(Battle,MoveTemp(Effects),MoveTemp(Fields),Error);
}
}
bool UOGGameCoreSubsystem::StartApprovedLuminousEncounter(
    const FOGTurnBattleState& InitialState,
    const FOGEntityId& RulerId,FString& OutError)
{
    return StartOwnedMechanismEncounter(InitialState,{}, {},{}, {},RulerId,{},OutError);
}

bool UOGGameCoreSubsystem::ApplyApprovedLuminousResolvedAction(
    const FOGResolvedCombatAction& Action,FString& OutError)
{
    return ApplyOwnedLuminousTurnAction(Action,OutError);
}

FOGTurnBattleState UOGGameCoreSubsystem::GetApprovedLuminousEncounterState() const
{
    return OwnedLuminousTurnBattle ? OwnedLuminousTurnBattle->GetState()
        : FOGTurnBattleState();
}

bool UOGGameCoreSubsystem::HasStagedTurnMotion(const FOGTurnBattleState& State) const
{
    if (const auto* Contact = StagedRulerCommand.Get(); Contact && Contact->IsRulerCommandStagedFor(State.BattleId))
        return true;
    for (const FOGCombatUnitState& Unit : State.Units)
        if (const auto* Body = UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),
            State.BattleId, Unit.UnitEntityId))
            if (const auto* Contact = Body->FindComponentByClass<UOGTurnContactActionComponent>();
                Contact && Contact->IsAwaitingAuthoredContact()) return true;
    return false;
}

bool UOGGameCoreSubsystem::IsNativeTurnInspectionPaused() const
{
    const auto* Battle = GetOwnedLuminousTurnBattle();
    return TurnInspectionOwner.IsValid() && Battle && Battle->GetState().BattleId == TurnInspectionBattleId &&
        Battle->GetState().Status == EOGTurnBattleStatus::Running &&
        Battle->GetState().ExecutionMode == EOGCombatExecutionMode::Turn;
}

bool UOGGameCoreSubsystem::SetNativeTurnInspection(UObject* Owner, bool bPause, FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || !Owner) return false;
    if (!bPause)
    {
        if (TurnInspectionOwner.Get() == Owner)
        {
            TurnInspectionOwner.Reset();
            TurnInspectionBattleId = FOGEntityId();
        }
        return true;
    }
    const auto* Battle = GetOwnedLuminousTurnBattle();
    if (!bCoreReady || bReleasingCanonicalRuntime || !Battle || Battle->GetState().Status != EOGTurnBattleStatus::Running ||
        Battle->GetState().ExecutionMode != EOGCombatExecutionMode::Turn ||
        (IsNativeTurnInspectionPaused() && TurnInspectionOwner.Get() != Owner))
    {
        Error = TEXT("The current turn formation is unavailable.");
        return false;
    }
    if (bSubmittingNativeAction || bNativeRecoveryAwaitingWorld || (WorldStore && WorldStore->IsWriteTransactionActive()) ||
        !Battle->GetPendingTriggeredActions().IsEmpty() || HasStagedTurnMotion(Battle->GetState()))
    {
        Error = TEXT("The formation can be inspected when the current action settles.");
        return false;
    }
    TurnInspectionOwner = Owner;
    TurnInspectionBattleId = Battle->GetState().BattleId;
    return true;
}

bool UOGGameCoreSubsystem::IsPlayerTurnAutoEnabled() const
{
    return bCoreReady && OwnedLuminousTurnBattle &&
        OwnedLuminousTurnBattle->GetState().Status==EOGTurnBattleStatus::Running &&
        OwnedLuminousTurnBattle->GetState().ExecutionMode==EOGCombatExecutionMode::Turn &&
        PlayerTurnAutoGrant.IsValid() && PlayerTurnAutoBattleId.IsValid() &&
        PlayerTurnAutoBattleId==OwnedLuminousTurnBattle->GetState().BattleId;
}

void UOGGameCoreSubsystem::CaptureLiveTurnSetupWitness(const FOGEntityId& Battle,const FOGCanonicalReadStamp& Transaction,
    int64 DefinitionRevision,const FGuid& Generation,bool bAdmitted)
{
    LiveTurnSetupWitness.Reset();
    FOGCanonicalReadStamp Published;
    const auto* Library=UOGDefinitionLibrary::Get();
    // Commit may synchronously notify observers. The transaction's final
    // mutation token must still be the published one when the chain resumes.
    if (bAdmitted && WorldStore && Library && Library->GetRevision()==DefinitionRevision &&
        PlayerTurnSetupGeneration==Generation && WorldStore->TryGetCanonicalReadStamp(Published) &&
        Published.DatabaseEpoch==Transaction.DatabaseEpoch && Published.LocalChanges==Transaction.LocalChanges &&
        Published.DataVersion==Transaction.DataVersion)
        LiveTurnSetupWitness.Emplace(FLiveTurnSetupWitness{Battle,Published,DefinitionRevision});
}

void UOGGameCoreSubsystem::RefreshPlayerTurnRules(const FOGPlayerProfileSettings& Settings)
{
    PlayerTurnSetupGeneration=FGuid::NewGuid();
    LiveTurnSetupWitness.Reset();
    FOGPlayerTurnTactics Parsed;
    if (FOGPlayerTurnTactics::Read(Settings.AutoCombatPresetJson,Parsed)) PlayerTurnTactics=MoveTemp(Parsed);
    else PlayerTurnTactics=FOGPlayerTurnTactics();
}

void UOGGameCoreSubsystem::SetPlayerTurnAutoEnabled(bool bEnabled)
{
    if (bEnabled && IsPlayerTurnAutoEnabled()) return;
    PlayerTurnAutoGrant.Invalidate();
    PlayerTurnAutoBattleId=FOGEntityId();
    if (bEnabled && bCoreReady && OwnedLuminousTurnBattle &&
        OwnedLuminousTurnBattle->GetState().Status==EOGTurnBattleStatus::Running &&
        OwnedLuminousTurnBattle->GetState().ExecutionMode==EOGCombatExecutionMode::Turn)
    {
        PlayerTurnAutoGrant=FGuid::NewGuid();
        PlayerTurnAutoBattleId=OwnedLuminousTurnBattle->GetState().BattleId;
    }
}

bool UOGGameCoreSubsystem::ReadOwnedBattleTeam(int32 TeamIndex, TArray<FOGEntityId>& Out, FString& Error) const
{
    Out.Reset();
    Error.Reset();
    if (!OwnedLuminousTurnBattle || !IsCoreReady())
    {
        Error = TEXT("No real encounter team is available.");
        return false;
    }

    TArray<FOGEntityId> Members;
    for (const FOGCombatUnitState& Unit : OwnedLuminousTurnBattle->GetState().Units)
    {
        if (Unit.TeamIndex != TeamIndex) continue;
        bool bOwned = false;
        if (!TryIsPlayerBattleParticipant(Unit.UnitEntityId, bOwned, Error)) return false;
        if (bOwned) Members.AddUnique(Unit.UnitEntityId);
    }
    Members.Sort([](const FOGEntityId& A, const FOGEntityId& B) { return A.ToString() < B.ToString(); });
    Out = MoveTemp(Members);
    return true;
}

bool UOGGameCoreSubsystem::TryIsPlayerBattleParticipant(
    const FOGEntityId& UnitId,bool& bOwned,FString& Error) const
{
    bOwned=false; Error.Reset();
    if (!bCoreReady || !WorldStore || !WorldStore->IsOpen() ||
        !OwnedLuminousTurnBattle || !ActiveCombatRulerId.IsValid() || !UnitId.IsValid())
    { Error=TEXT("The local encounter ownership is unavailable."); return false; }
    if (UnitId==ActiveCombatRulerId) { bOwned=true; return true; }
    bool Found=false; FOGCharacterManifestationRecord Record;
    if (!WorldStore->TryReadCharacterManifestation(UnitId,Found,Record,Error)) return false;
    // Even an incompatible or inactive owned copy must never be treated as
    // an independent NPC merely because its kit cannot be loaded.
    if (Found)
    {
        TArray<FOGEntityId> ContractRulers;
        if (!FOGSovereigntyService(*WorldStore).ListContractRulers(ActiveCombatRulerId,GetCanonicalWorldTick(),
            NAME_None,ContractRulers,Error)) return false;
        bOwned=ContractRulers.Contains(Record.OwningRulerId);
    }
    return true;
}

bool UOGGameCoreSubsystem::ReadOwnedApprovedLuminousSkills(
    const FOGEntityId& ManifestationId,const FOGEntityId& RulerId,
    FOGResolvedSkillSet& OutSkills,FString& OutError) const
{
    return ReadOwnedCharacterSkills(ManifestationId,RulerId,OutSkills,OutError);
}
bool UOGGameCoreSubsystem::ReadOwnedCharacterSkills(
    const FOGEntityId& ManifestationId,const FOGEntityId& RulerId,
    FOGResolvedSkillSet& OutSkills,FString& OutError) const
{
    OutSkills=FOGResolvedSkillSet(); OutError.Reset();
    const int64 Tick=GetCanonicalWorldTick();
    auto* Store=WorldStore.Get();
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !Store || !Store->IsOpen() ||
        Tick<0 || !ManifestationId.IsValid() || !RulerId.IsValid())
    { OutError=TEXT("No live owned Manifestation or canonical WorldStore."); return false; }
    const bool bTransaction=Store->IsWriteTransactionActive();
    auto* Library=UOGDefinitionLibrary::Get();
    if (Library && !bTransaction) Library->EnsureDiscovered();
    if (WorldStore.Get()!=Store || !bCoreReady || bReleasingCanonicalRuntime || GetCanonicalWorldTick()!=Tick)
    { OutError=TEXT("Owned kit requires the original canonical World and observation tick."); return false; }
    const int64 Revision=Library?Library->GetRevision():-1;
    const auto StampForScope=[&](FOGCanonicalReadStamp& Stamp)
    {
        return bTransaction ? Store->TryGetActiveTransactionReadStamp(Stamp) : Store->TryGetCanonicalReadStamp(Stamp);
    };
    FOGCanonicalReadStamp Before;
    if (!StampForScope(Before))
    { OutError=TEXT("Owned kit could not establish its exact canonical read scope."); return false; }
    bool Found=false;
    FName Kind;
    FString EntityJson;
    int64 EntityRevision=0;
    if (!Store->TryReadEntity(ManifestationId,Found,Kind,EntityJson,EntityRevision,OutError)) return false;
    if (!Found || Kind!=TEXT("character_manifestation"))
    { OutError=TEXT("Owned kit requires the actual canonical Manifestation entity."); return false; }
    FOGCharacterManifestationRecord Record;
    if (!Store->TryReadCharacterManifestation(ManifestationId,Found,Record,OutError)) return false;
    bool CommandAllowed=false;
    if (!FOGSovereigntyService(*Store).CanCommandManifestation(RulerId,ManifestationId,Tick,NAME_None,CommandAllowed,OutError)) return false;
    if (!Found || Record.ManifestationId!=ManifestationId || !CommandAllowed ||
        !Record.IdentityId.IsValid() || !Record.ActiveVersionId.IsValid() || !Record.IsLiveLifecycle() ||
        Record.AcquisitionWorldTick<0 || Record.AcquisitionWorldTick>Tick)
    { OutError=TEXT("Manifestation is not active and acquired by this Ruler at the current tick."); return false; }
    if (!FOGCharacterProgressionService::ValidateCurrentVersionAt(*Store,Record,Tick,OutError)) return false;
    FOGCharacterEffectiveKitProjection Effective;
    if (!FOGCharacterEffectiveKit::Resolve(*Store,ManifestationId,Record.IdentityId,Record.ActiveVersionId,
        Tick,GetOptionalPackageHost(),Effective,OutError)) return false;
    FOGResolvedSkillSet Candidate=MoveTemp(Effective.Skills);
    // A native kit callback/source load may have advanced the World or changed
    // the body's continuing Version. Do not publish a stale candidate packet.
    FOGCanonicalReadStamp After;
    if (WorldStore.Get()!=Store || !bCoreReady || bReleasingCanonicalRuntime || !Store->IsOpen() ||
        Store->IsWriteTransactionActive()!=bTransaction || GetCanonicalWorldTick()!=Tick ||
        (Library && Library->GetRevision()!=Revision) || !StampForScope(After) || After!=Before ||
        Candidate.CurrentForm!=Record.ActiveVersionId)
    { OutError=TEXT("Owned kit authority changed during exact Version resolution."); return false; }
    OutSkills=MoveTemp(Candidate);
    return true;
}

// Production GameCore owns only the session; all combat actions execute in the
// EXISTING FOGTurnBattle and registered content providers.
bool UOGGameCoreSubsystem::StartOwnedMechanismEncounter(
    const FOGTurnBattleState& InitialState,
    TArray<FOGCombatTriggerBinding> RegisteredTriggers,
    FOGCombatConditionEvaluator NativeConditions,
    FOGIdentityExclusivityContext IdentityContext,
    FOGRankSuppressionResolver RankResolver,
    const FOGEntityId& RulerId,
    FOGNativeCombatAuthorityOverrides AuthorityOverrides,
    FString& OutError,FName RecoveryProvider)
{
    if (!RequireNativeCombatHandoffReady(OutError)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction) { OutError=TEXT("Native encounter replacement cannot reenter an action transaction."); return false; }
    TGuardValue<bool> Submitting(bSubmittingNativeAction,true);
    if(OwnedLuminousTurnBattle &&
       OwnedLuminousTurnBattle->GetState().Status==EOGTurnBattleStatus::Running)
    {
        OutError=TEXT("Cannot replace a running canonical encounter.");
        return false;
    }
    if(!bCoreReady || bReleasingCanonicalRuntime || !WorldStore ||
       !WorldStore->IsOpen())
    {
        OutError=TEXT("Canonical WorldStore is unavailable; no encounter created.");
        return false;
    }
    const bool ExternalCallbacks=NativeConditions || IdentityContext.Override ||
        (RankResolver && PendingNativeRankRecovery.IsEmpty()) || !AuthorityOverrides.IsEmpty();
    TArray<FOGNativeCombatAuthorityRequirement> AuthorityRequirements;
    if (!FOGNativeCombatMechanisms::CollectAuthorities(InitialState.Units,AuthorityRequirements,OutError)) return false;
    if (RecoveryProvider.IsNone() && !ExternalCallbacks)
        RecoveryProvider=AuthorityRequirements.IsEmpty()?FName(TEXT("core.native")):FName(TEXT("core.mechanisms"));
    const bool Builtin=FOGNativeCombatMechanisms::IsBuiltinRecoveryProvider(RecoveryProvider);
    if ((!RecoveryProvider.IsNone() && !Builtin && !CombatRecoveryProviders.Contains(RecoveryProvider)) ||
        (Builtin && (ExternalCallbacks || !FOGNativeCombatMechanisms::IsCompatibleBuiltinRecovery(RecoveryProvider,AuthorityRequirements))))
    { OutError=TEXT("Encounter recovery provider does not match its installed native callback source."); return false; }
    TGuardValue<bool> RecoveryEnabled(bPendingNativeRecovery,!RecoveryProvider.IsNone());
    TGuardValue<FName> RecoveryFactory(PendingNativeRecoveryProvider,RecoveryProvider);
    // Opening source preparation is read-only. Retain the exact read stamp
    // and publication revision until the owned action transaction begins.
    if (WorldStore->IsWriteTransactionActive())
    { OutError=TEXT("Encounter opening requires its own canonical transaction."); return false; }
    auto* Definitions=UOGDefinitionLibrary::Get();
    if (Definitions) Definitions->EnsureDiscovered();
    const int64 AdmissionDefinitionRevision=Definitions?Definitions->GetRevision():-1;
    FOGCanonicalReadStamp AdmissionStamp;
    if (!WorldStore->TryGetCanonicalReadStamp(AdmissionStamp))
    { OutError=TEXT("Cannot establish a committed encounter admission snapshot."); return false; }
    TUniquePtr<FOGTurnBattle> Candidate=MakeUnique<FOGTurnBattle>();
    FOGTurnBattleState DevelopedState = InitialState;
    const int64 AdmissionWorldTick=GetCanonicalWorldTick();
    if (!ValidateCanonicalEncounterParticipants(DevelopedState,RulerId,AdmissionWorldTick,OutError)) return false;
    const EOGCombatExecutionMode RequestedMode=InitialState.ExecutionMode;
    DevelopedState.ExecutionMode=RequestedMode;
    if (RequestedMode==EOGCombatExecutionMode::World && !ValidateOwnedWorldParticipants(DevelopedState,RulerId,OutError)) return false;
    TMap<FOGEntityId,FOGCharacterEffectiveKitProjection> EffectiveKits;
    for (FOGCombatUnitState& Unit : DevelopedState.Units)
    {
        FOGCharacterEffectiveKitProjection Effective;
        if (!FOGCharacterEffectiveKit::Resolve(*WorldStore,Unit.UnitEntityId,Unit.IdentityId,Unit.SkillSet.CurrentForm,
            AdmissionWorldTick,GetOptionalPackageHost(),Effective,OutError)) return false;
        Unit.SkillSet=Effective.Skills; Unit.EffectiveKitAuthorityJson=Effective.AuthorityJson;
        EffectiveKits.Add(Unit.UnitEntityId,MoveTemp(Effective));
        if (!FOGOwnedEquipmentService(*WorldStore).ProjectCombatUnit(Unit, OutError) ||
            !FOGCharacterDevelopmentService(*WorldStore).ProjectCombatUnit(Unit, OutError, TOptional<int64>(AdmissionWorldTick)) ||
            !FOGCombatVitalityService(*WorldStore).Project(Unit,OutError)) return false;
    }
    FString FormationError;
    if (!FOGTurnFormationPresets::ApplyToOpening(*WorldStore, RulerId, DevelopedState, FormationError))
        UE_LOG(LogOfflineGame, Warning, TEXT("Turn formation could not be loaded. %s"), *FormationError);
    TArray<FOGNativePassiveBinding> NativePassives;
    for (const auto& Unit:DevelopedState.Units)
    {
        if (const auto* Mechanism=FOGNativeCombatMechanisms::Find(Unit))
            if (!Mechanism->ValidateKit(Unit.SkillSet,OutError)) return false;
        for (const auto& Skill:Unit.SkillSet.PassiveSkills)
        {
            if (FOGNativeCombatMechanisms::FindForSkill(Unit,Skill)) continue;
            const auto* Specification=EffectiveKits.FindChecked(Unit.UnitEntityId).FindSynthesizedPassive(Skill);
            if (!Specification)
            {
                const auto* Passive=Definitions?Cast<UOGNativeCombatPassive>(Definitions->Resolve(TEXT("passive"),Skill)):nullptr;
                if (!Passive || !Passive->ValidateDefinition(OutError))
                { if (OutError.IsEmpty()) OutError=TEXT("Missing compatible native passive: ")+Skill.ToString(); return false; }
                Specification=&Passive->Specification;
            }
            if (!Specification->Validate(OutError) || !Specification->MatchesSource(Unit))
            { if (OutError.IsEmpty()) OutError=TEXT("The native passive differs from its actual earned or installed grant."); return false; }
            FOGNativePassiveBinding Binding; Binding.OwnerUnitId=Unit.UnitEntityId; Binding.Specification=*Specification;
            NativePassives.Add(MoveTemp(Binding));
        }
    }
    if(!Candidate->Initialize(DevelopedState,MoveTemp(RegisteredTriggers),
        MoveTemp(NativeConditions),MoveTemp(IdentityContext),
        MoveTemp(RankResolver),NativePassives,OutError))
        return false;
    if (!FOGDomainPowerExecution::ApplyCombatProjection(*WorldStore,*Candidate,AdmissionWorldTick,
        GetOptionalPackageHost(),OutError,RulerId)) return false;
    Candidate->BindSourceCapabilities(MakeCanonicalCombatCapabilityResolver());
    Candidate->BindSkillAuthority(MakeCanonicalCombatSkillResolver());
    Candidate->BindCanonicalConditions(MakeCanonicalCombatConditionResolver());
    Candidate->BindFieldWitnesses(MakeCanonicalCombatFieldWitnessResolver());
    Candidate->BindSpatialConditions(MakeCanonicalCombatSpatialResolver());
    Candidate->CanonicalOperations=MakeCanonicalCombatOperationExecutor();
    Candidate->RequireNativeActionExecutors(true);
    if (!FOGNativeCombatMechanisms::BindAuthorities(*Candidate,*WorldStore,RulerId,
        AuthorityRequirements,AuthorityOverrides,OutError)) return false;
    if (auto* Library=UOGDefinitionLibrary::Get())
        for (const auto& Unit:Candidate->GetState().Units)
        {
            const auto* Kit=Cast<UOGCharacterGameplayDefinition>(Library->Resolve(TEXT("character"),Unit.SkillSet.CurrentForm));
            const auto* Mechanism=FOGNativeCombatMechanisms::Find(Unit);
            if (!Kit || (Mechanism && !Mechanism->ClaimsSkill)) continue;
            if (Kit->IdentityId!=Unit.IdentityId ||
                !FOGNativeCombatMechanisms::MatchesKit(EffectiveKits.FindChecked(Unit.UnitEntityId).Skills,Unit.SkillSet))
            { OutError=TEXT("A battle participant does not match its shared character definition."); return false; }
            for (const auto& Ref:Kit->BattleResources)
            {
                const auto* Resource=Cast<UOGCombatResourceDefinition>(Library->Resolve(Ref.System,Ref.Id));
                if (!Resource || !Candidate->ConfigureNativeResource(Unit.UnitEntityId,Resource->Specification,OutError)) return false;
            }
        }
    if (Definitions)
        for (const auto& Pair:EffectiveKits)
            for (const auto& Ref:Pair.Value.Resources)
            {
                const auto* Resource=Cast<UOGCombatResourceDefinition>(Definitions->Resolve(Ref.System,Ref.Id));
                if (!Resource || !Candidate->ConfigureNativeResource(Pair.Key,Resource->Specification,OutError)) return false;
            }
    for (const auto& Binding:NativePassives)
    {
        TArray<FOGDefinitionReference> Required; Binding.Specification.CollectRequiredDefinitions(Required);
        TArray<FOGContentId> Effects,Fields;
        for (const auto& Ref:Required)
            if (Ref.System==TEXT("effect")) Effects.AddUnique(Ref.Id);
            else if (Ref.System==UOGNativeCombatFieldDefinition::SystemId()) Fields.AddUnique(Ref.Id);
        if (!AdmitSharedNativeReferences(*Candidate,MoveTemp(Effects),MoveTemp(Fields),OutError)) return false;
    }
    for (const auto& Id:Candidate->GetState().RulerCommandSlots)
    {
        if (Id.IsEmpty()) continue;
        const auto* Command=Definitions?Cast<UOGRulerTurnCommand>(Definitions->Resolve(UOGRulerTurnCommand::SystemId(),Id)):nullptr;
        if (!Command || !Command->ValidateDefinition(OutError))
        { if (OutError.IsEmpty()) OutError=TEXT("An equipped Ruler Command is not installed."); return false; }
        TArray<FOGDefinitionReference> Effects;
        Command->CollectRecipientStackEffects(Effects);
        TArray<FOGContentId> EffectIds;
        for (const auto& Ref:Effects)
        {
            if (Ref.System!=TEXT("effect"))
            { OutError=TEXT("An equipped Ruler Command requires an exact shared recipient effect."); return false; }
            EffectIds.AddUnique(Ref.Id);
        }
        if (!AdmitSharedNativeReferences(*Candidate,MoveTemp(EffectIds),{},OutError)) return false;
    }
    // Admit the shared skill library once per encounter. Copies connect by their actual owned kit.
    TArray<UDataAsset*> SharedAbilities;
    if (auto* Library=UOGDefinitionLibrary::Get())
        for (const auto& Unit:Candidate->GetState().Units)
        {
            TArray<FOGContentId> Skills=Unit.SkillSet.ActiveSkills;
            Skills.Append(Unit.SkillSet.GetUltimateSkills());
            for (const auto& Skill:Skills)
                if (!FOGNativeCombatMechanisms::FindForSkill(Unit,Skill))
                    if (auto* Ability=Cast<UOGNativeCombatAbility>(Library->Resolve(TEXT("ability"),Skill)))
                        SharedAbilities.AddUnique(Ability);
        }
    if (Definitions)
        for (const auto& Binding:NativePassives) for (const auto& Rule:Binding.Specification.Triggers)
            for (const auto& Skill:Rule.Trigger.ActionIds)
            {
                const auto* Owner=Candidate->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Binding.OwnerUnitId;});
                if (Rule.SpecializedActionIds.Contains(Skill))
                {
                    const auto* M=Owner?FOGNativeCombatMechanisms::FindForSkill(*Owner,Skill):nullptr;
                    if (!M || !M->AdmitsReaction(Skill))
                    { OutError=TEXT("Missing source-compatible specialized reaction adapter: ")+Skill.ToString(); return false; }
                    continue;
                }
                const auto* Effective=EffectiveKits.Find(Binding.OwnerUnitId);
                if (const auto* Derived=Effective?Effective->FindSynthesizedAbility(Skill):nullptr)
                {
                    if (!Owner || !Derived->Validate(OutError) || !Derived->MatchesSource(Owner->IdentityId,Owner->SkillSet.CurrentForm))
                    { if (OutError.IsEmpty()) OutError=TEXT("An invented passive has no source-compatible retained reaction."); return false; }
                    continue; // Its exact receipt-backed definition is registered below.
                }
                auto* Ability=Cast<UOGNativeCombatAbility>(Definitions->Resolve(TEXT("ability"),Skill));
                if (!Ability || !Owner || !Ability->ValidateInstalled(OutError) ||
                    !Ability->Definition.MatchesSource(Owner->IdentityId,Owner->SkillSet.CurrentForm))
                { if (OutError.IsEmpty()) OutError=TEXT("Missing source-compatible native reaction action: ")+Skill.ToString(); return false; }
                SharedAbilities.AddUnique(Ability);
            }
    for (auto* Asset:SharedAbilities)
    {
        const auto* Ability=CastChecked<UOGNativeCombatAbility>(Asset);
        const auto& D=Ability->Definition;
        const bool Used=Candidate->GetState().Units.ContainsByPredicate([&](const FOGCombatUnitState& U)
        {
            return !FOGNativeCombatMechanisms::FindForSkill(U,D.SkillId) &&
                D.MatchesSource(U.IdentityId,U.SkillSet.CurrentForm) &&
                Candidate->CanAdmitNativeAbility(U,D.SkillId);
        });
        if (Used && (!Ability->ValidateInstalled(OutError) || !AdmitSharedNativeEffects(*Candidate,D,OutError) || !Candidate->RegisterNativeAbility(D,OutError))) return false;
    }
    if (auto* Library=UOGDefinitionLibrary::Get())
    {
        TArray<UDataAsset*> WorldDefinitions; Library->List(TEXT("world_ability"),UOGWorldAbilityDefinition::StaticClass(),WorldDefinitions);
        for (auto* Asset:WorldDefinitions)
        {
            const auto* D=CastChecked<UOGWorldAbilityDefinition>(Asset);
            if (Candidate->GetState().Units.ContainsByPredicate([&](const auto& Unit)
                { return D->Specification.Matches(Unit) && Candidate->CanAdmitNativeAbility(Unit,D->Specification.SkillId) &&
                    !FOGNativeCombatMechanisms::FindForSkill(Unit,D->Specification.SkillId); }) &&
                (!D->ValidateDefinition(OutError) || !Candidate->RegisterWorldAbility(D->Specification,OutError,D->DefinitionId))) return false;
        }
    }
    for (const auto& Pair:EffectiveKits)
        for (const auto& Derived:Pair.Value.Synthesized)
        {
            if (Derived.IsPassive() && !Pair.Value.Skills.PassiveSkills.Contains(Derived.GetSkillId())) continue;
            if (!Derived.IsPassive() && (!AdmitSharedNativeEffects(*Candidate,Derived.Ability,OutError) ||
                !Candidate->RegisterNativeAbility(Derived.Ability,OutError) ||
                (Derived.bHasWorldAbility && !Candidate->RegisterWorldAbility(Derived.WorldAbility,OutError,Derived.GetSkillId())))) return false;
            for (const auto& Reaction:Derived.ReactionAbilities)
                if (!AdmitSharedNativeEffects(*Candidate,Reaction,OutError) || !Candidate->RegisterNativeAbility(Reaction,OutError)) return false;
        }
    if (RequestedMode!=EOGCombatExecutionMode::Turn && !Candidate->SetExecutionMode(RequestedMode,OutError)) return false;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> CandidateConsumers;
    if (!PinEncounterDefinitions(*Candidate,CandidateConsumers,OutError)) return false;
    FOGNativeBattlefieldTransaction NativeFields;
    if (!NativeFields.Begin(*this,*Candidate,OutError)) return false;
    FOGCanonicalReadStamp BeforeOpening;
    if (!WorldStore->TryGetCanonicalReadStamp(BeforeOpening) || BeforeOpening!=AdmissionStamp ||
        (Definitions && Definitions->GetRevision()!=AdmissionDefinitionRevision))
    { OutError=TEXT("Canonical state or definitions changed during encounter admission."); return false; }
    if (!WorldStore->BeginTransaction(OutError)) return false;
    auto RollbackOpening=[&](){FString Ignored; WorldStore->RollbackTransaction(Ignored); return false;};
    FOGCanonicalReadStamp OpeningStamp;
    if (!WorldStore->TryGetActiveTransactionReadStamp(OpeningStamp) || OpeningStamp.TransactionDepth!=1 ||
        OpeningStamp.DatabaseEpoch!=AdmissionStamp.DatabaseEpoch || OpeningStamp.LocalChanges!=AdmissionStamp.LocalChanges)
    { OutError=TEXT("The opening transaction does not match the admitted state."); return RollbackOpening(); }
    if (PendingCanonicalRematchHistory.IsValid() && !FOGCanonicalRematchService(*WorldStore).Admit(
        PendingCanonicalRematchHistory,PendingCanonicalRematchConfirmation,RulerId,DevelopedState,
        GetCanonicalWorldTick(),OutError,GetOptionalPackageHost())) return RollbackOpening();
    TSharedPtr<FJsonObject> SetupReferences;
    const FGuid OpeningSetupGeneration=PlayerTurnSetupGeneration;
    const int64 OpeningDefinitionRevision=Definitions?Definitions->GetRevision():-1;
    if (RequestedMode==EOGCombatExecutionMode::Turn && DevelopedState.EncounterDefinitionId.IsValid())
    {
        FString PackageClosure,SourceClosure,SetupError;
        if (EncodeEncounterDefinitionClosure(CandidateConsumers,PackageClosure,SetupError) &&
            EncodeEncounterDefinitionSources(CandidateConsumers,SourceClosure,SetupError))
            SetupReferences=FOGCombatActionJournal::CaptureTurnOpeningSetupReferences(*WorldStore,
                DevelopedState,RulerId,GetPlayerTurnTactics(),PackageClosure,SourceClosure);
    }
    {
        TGuardValue<bool> Evaluation(bEvaluatingCanonicalCombatTransaction,true);
        TMap<FString,int32> Activations;
        TGuardValue<TMap<FString,int32>*> Budget(Candidate->NativeRootActivationBudget,&Activations);
        if (!Candidate->ResolveNativeOpeningReactions(OutError) ||
            !SettleNativeCombatFieldObservations(*Candidate,OutError)) return RollbackOpening();
    }
    if (!NativeFields.Prepare(*Candidate,OutError)) return RollbackOpening();
    FOGWorldEvent OpeningEvent;
    if (!FOGCombatActionJournal::BuildEncounterStartedEvent(DevelopedState,Candidate->GetState(),
        Candidate->GetLastNativeReactions(),RulerId,GetCanonicalWorldTick(),OpeningEvent,OutError,SetupReferences)) return RollbackOpening();
    if (PendingCanonicalRematchHistory.IsValid() && !OGCanonicalRecurrence::MarkOpening(
        *WorldStore,OpeningEvent,PendingCanonicalRematchHistory,OutError)) return RollbackOpening();
    if (DevelopedState.EncounterDefinitionId.IsValid())
    {
        FOGWorldEvent PreviousVictory; FOGEntityId PreviousOpening;
        FString PreviousVictoryError;
        if (FOGCombatRewardService(*WorldStore).ReadLastAuthoredVictory(RulerId,DevelopedState.EncounterDefinitionId,
                PreviousVictory,PreviousOpening,PreviousVictoryError) &&
            PreviousVictory.EventId.IsValid() && PreviousVictory.WorldTick<=OpeningEvent.WorldTick)
        {
            TSharedPtr<FJsonObject> OpeningPayload;
            if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(OpeningEvent.PayloadJson),OpeningPayload) &&
                OpeningPayload.IsValid())
            {
                OpeningPayload->SetStringField(TEXT("previous_authored_victory_receipt_id"),PreviousVictory.EventId.ToString());
                OpeningPayload->SetStringField(TEXT("previous_authored_victory_opening_id"),PreviousOpening.ToString());
                // Strict continuous proof includes the weaker same-setup
                // proof; avoid walking the retained input chain twice when
                // the stronger evidence is already established.
                const bool bContinuousPriorSetup=FOGCombatActionJournal::PreviousManualTurnOpeningSetupMatches(
                    *WorldStore,OpeningEvent,PreviousVictory,PreviousOpening,true);
                if (bContinuousPriorSetup || FOGCombatActionJournal::PreviousManualTurnOpeningSetupMatches(
                    *WorldStore,OpeningEvent,PreviousVictory,PreviousOpening))
                    OpeningPayload->SetBoolField(TEXT("previous_manual_turn_same_opening_setup_evidence"),true);
                if (bContinuousPriorSetup)
                    OpeningPayload->SetBoolField(TEXT("previous_manual_turn_continuous_setup_evidence"),true);
                FString WithContext;
                if (FJsonSerializer::Serialize(OpeningPayload.ToSharedRef(),TJsonWriterFactory<>::Create(&WithContext)))
                    OpeningEvent.PayloadJson=MoveTemp(WithContext);
            }
        }
        // Match the exact current setup against retained manual victories,
        // not just the latest victory pointer (which can change after Auto
        // or a different team clears). Keep these two contexts distinct.
        if (SetupReferences.IsValid())
        {
            FOGWorldEvent MatchingVictory; FOGEntityId MatchingOpening;
            FString MatchingError;
            if (FOGCombatRewardService(*WorldStore).FindMatchingManualTurnVictory(
                    OpeningEvent,MatchingVictory,MatchingOpening,MatchingError) &&
                MatchingVictory.EventId.IsValid())
            {
                TSharedPtr<FJsonObject> OpeningPayload;
                if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(OpeningEvent.PayloadJson),OpeningPayload) &&
                    OpeningPayload.IsValid())
                {
                    OpeningPayload->SetStringField(TEXT("matching_manual_turn_victory_receipt_id"),MatchingVictory.EventId.ToString());
                    OpeningPayload->SetStringField(TEXT("matching_manual_turn_opening_id"),MatchingOpening.ToString());
                    FString WithContext;
                    if (FJsonSerializer::Serialize(OpeningPayload.ToSharedRef(),TJsonWriterFactory<>::Create(&WithContext)))
                        OpeningEvent.PayloadJson=MoveTemp(WithContext);
                }
            }
        }
        // Previous win context is historical evidence only. Missing or older
        // unsupported context neither blocks a new battle nor grants auto-play.
    }
    FOGNativeBattleOutcome OpeningOutcome;
    FString HistoryPackages,HistorySources;
    if (!EncodeEncounterDefinitionClosure(CandidateConsumers,HistoryPackages,OutError) ||
        !EncodeEncounterDefinitionSources(CandidateConsumers,HistorySources,OutError)) return RollbackOpening();
    if (!AttachCanonicalCombatEvidence(*Candidate,0,OpeningEvent,OutError) ||
        !WorldStore->AppendWorldEvent(OpeningEvent,OutError) ||
        !FOGCombatVitalityService(*WorldStore).Commit(DevelopedState,Candidate->GetState(),RulerId,OpeningEvent,OutError) ||
        (Candidate->GetState().Status==EOGTurnBattleStatus::Completed &&
         !FOGCombatRewardService(*WorldStore).ApplyCommittedVictory(Candidate->GetState(),RulerId,OpeningEvent,OpeningOutcome,OutError)) ||
        !FOGCombatHistoryService(*WorldStore).RecordOpening(*Candidate,DevelopedState,NativePassives,PendingNativeRankRecovery,
            HistoryPackages,HistorySources,RulerId,OpeningEvent,GetOptionalPackageHost(),OutError) ||
        !PersistNativeEncounter(*Candidate,RulerId,OpeningEvent,nullptr,true,OutError,&CandidateConsumers)) return RollbackOpening();
    FOGCanonicalReadStamp OpeningFinal;
    const bool bCaptureOpeningSetup=SetupReferences.IsValid() && WorldStore->TryGetActiveTransactionReadStamp(OpeningFinal);
    if (!WorldStore->CommitTransaction(OutError)) return RollbackOpening();
    CaptureLiveTurnSetupWitness(DevelopedState.BattleId,OpeningFinal,OpeningDefinitionRevision,
        OpeningSetupGeneration,bCaptureOpeningSetup);
    LastNativeBattleOutcome=MoveTemp(OpeningOutcome);
    OwnedLuminousTurnBattle=MoveTemp(Candidate);
    ActiveEncounterDefinitionConsumers=MoveTemp(CandidateConsumers);
    SetPlayerTurnAutoEnabled(false);
    ActiveCombatRulerId=RulerId; PendingNativeRecoveryRetry={};
    bActiveNativeRecovery=bPendingNativeRecovery; ActiveNativeRecoveryProvider=PendingNativeRecoveryProvider;
    ActiveNativeRankRecovery=PendingNativeRankRecovery;
    bNativeRecoveryAwaitingWorld=false; bNativeEncounterRestored=false; NativeEncounterRecoveryStatus=bActiveNativeRecovery
        ? TEXT("Encounter recovery is saved with committed actions.")
        : TEXT("This encounter requires its specialized native recovery provider.");
    NativeWorldCastRequests.Reset(); LastWorldCombatSeconds=-1; WorldCombatFractionalMilliseconds=0;
    CommittedNativeActionIds.Reset();
    for (const auto& R:OwnedLuminousTurnBattle->GetLastNativeReactions())
        if (R.bExecuted) CommittedNativeActionIds.Add(R.Action.ActionId);
    LastNativeCombatEvent = FOGNativeCombatEventProvenance();
    const auto OpeningReactions=OwnedLuminousTurnBattle->GetLastNativeReactions();
    const auto OpeningState=OwnedLuminousTurnBattle->GetState();
    LastNativeOpeningReceipt=LastNativeBattleReceipt=OpeningEvent.EventId;
    // An authored BattleStart reaction can already settle the encounter.
    // Expose its actual receipt, not a fictional ordinary action.
    if (OpeningState.Status==EOGTurnBattleStatus::Completed)
        SetCommittedNativeCombatProvenance(OpeningEvent,OpeningState,nullptr);
    if (!LastNativeBattleOutcome.RewardEventIds.IsEmpty())
        if (auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
            Session && Session->BoundRulerId==ActiveCombatRulerId)
        { FString Warning; if (!Session->RefreshCanonicalProjections(Warning)) UE_LOG(LogTemp,Warning,TEXT("Opening rewards saved; Ruler view refresh failed: %s"),*Warning); }
    TArray<FOGResolvedCombatAction> OpeningNotifications;
    for (const auto& Reaction:OpeningReactions)
        if (Reaction.bExecuted) OpeningNotifications.Add(Reaction.Action);
    QueueNativeCombatPublication(OpeningEvent,MoveTemp(OpeningNotifications),&NativeFields);
    return true;
}

bool UOGGameCoreSubsystem::ConfigureOwnedNativeAbilities(const FOGEntityId& UnitId,
    const TArray<UOGNativeCombatAbility*>& Abilities,const TArray<FOGContentId>& RequiredSkills,FString& Error)
{
    Error.Reset();
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime || !OwnedLuminousTurnBattle ||
        OwnedLuminousTurnBattle->GetState().Status!=EOGTurnBattleStatus::Running || RequiredSkills.IsEmpty())
    { Error=TEXT("No live owned encounter is available for native ability admission."); return false; }
    FOGTurnBattle Candidate=*OwnedLuminousTurnBattle;
    TGuardValue<bool> Admitting(bSubmittingNativeAction,true);
    Candidate.BindFieldWitnesses(MakeCanonicalCombatFieldWitnessResolver());
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> NewConsumers;
    if (!WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() || !LastNativeBattleReceipt.IsValid())
    { Error=TEXT("Ability admission requires a settled canonical encounter receipt."); return false; }
    const auto* Unit=Candidate.GetState().Units.FindByPredicate(
        [&UnitId](const FOGCombatUnitState& U) { return U.UnitEntityId==UnitId; });
    if (!Unit || !Unit->CanAct()) { Error=TEXT("Native ability source is not an active real battle participant."); return false; }
    for (const auto* Ability:Abilities)
    {
        if (!Ability || !Ability->ValidateInstalled(Error)) return false;
        auto* Library=UOGDefinitionLibrary::Get();
        auto Lease=Library?Library->AcquireAssetConsumer(const_cast<UOGNativeCombatAbility*>(Ability),
            OptionalPackageHost.Get(),Error,true):
            FOGDefinitionConsumerLease::ForBase(OptionalPackageHost.Get(),FSoftObjectPath(Ability),Error);
        if (!Lease) return false;
        NewConsumers.Add(MoveTemp(Lease));
        const auto& D=Ability->Definition;
        if (!D.MatchesSource(Unit->IdentityId,Unit->SkillSet.CurrentForm) || !RequiredSkills.Contains(D.SkillId))
        { Error=TEXT("An authored ability asset belongs to a different source kit or policy."); return false; }
        if (!AdmitSharedNativeEffects(Candidate,D,Error) || !Candidate.RegisterNativeAbility(D,Error)) return false;
        bool Matched=false;
        for (const auto& Pair:Candidate.NativeAbilities)
            if (Pair.Value==D)
            {
                const FString Path=FSoftObjectPath(Ability).ToString();
                if (const auto* Previous=Candidate.NativeAbilityAssetPaths.Find(Pair.Key); Previous && *Previous!=Path)
                { Error=TEXT("Cannot replace the exact admitted native ability asset."); return false; }
                Candidate.NativeAbilityAssetPaths.Add(Pair.Key,Path); Matched=true;
            }
        if (!Matched) { Error=TEXT("Admitted ability has no retained definition identity."); return false; }
    }
    for (const auto& Skill:RequiredSkills)
        if (!Candidate.HasNativeActionExecutor(*Unit,Skill,Error)) return false;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> PublishedConsumers;
    if (!PinEncounterDefinitions(Candidate,PublishedConsumers,Error)) return false;
    FOGWorldEvent Receipt; Receipt.EventId=LastNativeBattleReceipt; Receipt.WorldTick=GetCanonicalWorldTick();
    if (!WorldStore->BeginTransaction(Error)) return false;
    if (!PersistNativeEncounter(Candidate,ActiveCombatRulerId,Receipt,nullptr,false,Error,&PublishedConsumers) ||
        !WorldStore->CommitTransaction(Error))
    { FString Ignored; WorldStore->RollbackTransaction(Ignored); return false; }
    *OwnedLuminousTurnBattle=MoveTemp(Candidate);
    // The full new source closure (including direct base assets) remains live
    // and recoverable from the same settled canonical encounter receipt.
    ActiveEncounterDefinitionConsumers=MoveTemp(PublishedConsumers);
    return true;
}

bool UOGGameCoreSubsystem::ApplyOwnedLuminousTurnAction(
    const FOGResolvedCombatAction& Action,FString& OutError)
{
    return ApplyOwnedTurnActionTransaction(Action,nullptr,OutError);
}

bool UOGGameCoreSubsystem::ApplyOwnedTurnActionTransaction(const FOGResolvedCombatAction& Action,
    const UOGTurnContactActionComponent* Contact,FString& OutError)
{
    if (!RequireNativeCombatHandoffReady(OutError)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction) { OutError=TEXT("Native combat actions cannot reenter an active transaction."); return false; }
    TGuardValue<bool> Submitting(bSubmittingNativeAction,true);
    if(!bCoreReady || bReleasingCanonicalRuntime ||
       !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() ||
       !OwnedLuminousTurnBattle ||
       OwnedLuminousTurnBattle->GetState().Status!=EOGTurnBattleStatus::Running)
    {
        OutError=TEXT("No active GameCore-owned encounter or available action transaction.");
        return false;
    }
    if (!Action.ActionId.IsValid() || CommittedNativeActionIds.Contains(Action.ActionId))
    { OutError=TEXT("Native command requires a fresh request ID; this action is invalid or already committed."); return false; }
    if (OwnedLuminousTurnBattle->GetState().ExecutionMode!=EOGCombatExecutionMode::Turn)
    { OutError=TEXT("World commands execute through their native cast/contact pipeline."); return false; }
    if (IsNativeTurnInspectionPaused() || IsRulerTurnCommandStaged())
    { OutError = TEXT("Wait for the current Turn interaction to finish."); return false; }
    UWorld* World=GetWorld();
    const auto* Presentation=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>():nullptr;
    const auto Encounter=OwnedLuminousTurnBattle->GetState().BattleId;
    const bool bWorldPresentation=World && World->IsGameWorld() && Presentation &&
        Presentation->GetMode()==EOGPresentationMode::World;
    const auto* SourceBody=World && World->IsGameWorld()?
        UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(World,Encounter,Action.SourceUnitId):nullptr;
    if (SourceBody || bWorldPresentation || Contact)
    {
        // The compatibility command may still submit a non-embodied
        // strategic action, but it does not prove a rendered Turn contact,
        // even when a participant is temporarily not streamed.
        if (!Contact || !SourceBody || Contact->GetOwner()!=SourceBody || Contact->GetWorld()!=World ||
            !Contact->OwnsResolvedPhysicalSettlement(Encounter,Action))
        { OutError=TEXT("Embodied Turn action requires its exact source motion contact."); return false; }
    }
    // Field publication can synchronously change control. An NPC decision
    // must not become an owned spend, even through the compatibility entry.
    bool bInitiallyOwned=false;
    if (!TryIsPlayerBattleParticipant(Action.SourceUnitId,bInitiallyOwned,OutError)) return false;
    const auto StagedProvenance=Contact ? Contact->StagedProvenance : EOGTurnCommandProvenance::Unknown;
    if (Contact && (bInitiallyOwned ?
        (StagedProvenance!=EOGTurnCommandProvenance::LocalPlayerContact &&
         StagedProvenance!=EOGTurnCommandProvenance::LocalPlayerAutoContact) :
         StagedProvenance!=EOGTurnCommandProvenance::NonPlayer))
    { OutError=TEXT("This contact no longer has the authority that selected it."); return false; }
    if (!ObserveOwnedNativeFields(OutError)) return false;
    if (!RequireNativeCombatHandoffReady(OutError)) return false;
    if (!OwnedLuminousTurnBattle || OwnedLuminousTurnBattle->GetState().BattleId!=Encounter ||
        OwnedLuminousTurnBattle->GetState().Status!=EOGTurnBattleStatus::Running ||
        OwnedLuminousTurnBattle->GetState().ExecutionMode!=EOGCombatExecutionMode::Turn)
    { OutError=TEXT("The actual field observation ended the original Turn decision."); return false; }
    if (Contact && (!IsValid(Contact) || !IsValid(SourceBody) ||
        UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),Encounter,Action.SourceUnitId)!=SourceBody ||
        !Contact->OwnsResolvedPhysicalSettlement(Encounter,Action)))
    { OutError=TEXT("Field consequences invalidated the original physical Turn contact."); return false; }
    FOGTurnBattle Candidate = *OwnedLuminousTurnBattle;
    FOGPreparedEarnedKitBoundary EarnedKits;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> EarnedConsumers;
    if (!PrepareOwnedEarnedKits(Candidate,EarnedKits,EarnedConsumers,OutError)) return false;
    const bool bEarnedKitsChanged=Candidate.GetNativeAbilityRevision()!=OwnedLuminousTurnBattle->GetNativeAbilityRevision();
    const FString GroundedDecision=Contact?Contact->StagedGrounded:FString();
    if (!GroundedDecision.IsEmpty())
    {
        if (bEarnedKitsChanged || !Contact || Contact->StagedAdaptive.IsSet() ||
            (StagedProvenance!=EOGTurnCommandProvenance::LocalPlayerAutoContact &&
             StagedProvenance!=EOGTurnCommandProvenance::NonPlayer))
        { OutError=TEXT("The advisory preference no longer belongs to this exact autonomous contact."); return false; }
        // The earned-kit read stamp encloses the same immutable committed
        // source reads and must still match on entering the transaction.
        if (!FOGGroundedTurnSelection::Revalidate(*this,*OwnedLuminousTurnBattle,Action,GroundedDecision,OutError))
            return false;
    }
    const auto& CommandConsumers=bEarnedKitsChanged?EarnedConsumers:ActiveEncounterDefinitionConsumers;
    const auto* CommandLibrary=UOGDefinitionLibrary::Get();
    const int64 CommandDefinitionRevision=CommandLibrary?CommandLibrary->GetRevision():-1;
    const FGuid CommandSetupGeneration=PlayerTurnSetupGeneration;
    FOGCanonicalReadStamp CommandStart;
    bool bLiveSetupContinuity=LiveTurnSetupWitness.IsSet() && !bNativeEncounterRestored &&
        LiveTurnSetupWitness->Battle==Encounter && LiveTurnSetupWitness->DefinitionRevision==CommandDefinitionRevision &&
        WorldStore->TryGetCanonicalReadStamp(CommandStart) && CommandStart==LiveTurnSetupWitness->Stamp;
    FOGNativeBattlefieldTransaction NativeFields;
    if (!NativeFields.Begin(*this,Candidate,OutError)) return false;
    if (!WorldStore->BeginTransaction(OutError)) return false;
    auto RollbackAction=[&](){FString Ignored; WorldStore->RollbackTransaction(Ignored); return false;};
    if (!FOGEarnedKitBoundaryPreparation::ValidateTransaction(*WorldStore,*OwnedLuminousTurnBattle,
        LastNativeBattleReceipt,GetCanonicalWorldTick(),EarnedKits,OutError)) return RollbackAction();
    if (!ReconcileOwnedActionBaseline(Candidate,OutError)) return RollbackAction();
    bool bStillOwned=false;
    if (!TryIsPlayerBattleParticipant(Action.SourceUnitId,bStillOwned,OutError)) return RollbackAction();
    if (bInitiallyOwned!=bStillOwned || (Contact && Contact->StagedProvenance!=StagedProvenance))
    {
        OutError=TEXT("The original Turn participant changed control before settlement.");
        return RollbackAction();
    }
    if (StagedProvenance==EOGTurnCommandProvenance::NonPlayer &&
        !Contact->IsStagedNonPlayerCurrent(*this,Candidate,Action,true,OutError)) return RollbackAction();
    if (StagedProvenance==EOGTurnCommandProvenance::LocalPlayerAutoContact &&
        !Contact->IsStagedAutoCurrent(*this,Candidate,Action,true,OutError)) return RollbackAction();
    if (Contact && Contact->StagedAdaptive.IsSet() &&
        (StagedProvenance!=EOGTurnCommandProvenance::LocalPlayerAutoContact || !bStillOwned || !IsPlayerTurnAutoEnabled() ||
        !Contact->StagedAdaptive->Matches(Candidate,LastNativeBattleReceipt,Action)))
    { OutError=TEXT("The adaptive selection no longer authorizes this exact physical action."); return RollbackAction(); }
    const auto CommandProvenance=!bStillOwned ? EOGTurnCommandProvenance::NonPlayer :
        StagedProvenance!=EOGTurnCommandProvenance::Unknown ? StagedProvenance :
        EOGTurnCommandProvenance::OwnedWithoutInputProof;
    const FOGTurnBattleState Before=Candidate.GetState();
    TSharedPtr<FJsonObject> EquipmentUse;
    if (!FOGEquipmentGameplayService(*WorldStore,GetOptionalPackageHost()).CaptureUse(Before,GetCanonicalWorldTick(),EquipmentUse,OutError)) return RollbackAction();
    const int64 WorldTick = CanonicalClock ? CanonicalClock->GetCanonicalWorldTick() : -1;
    bool bOpeningSetupReferencesMatch=false;
    FString PackageClosure,SourceClosure;
    if (Before.EncounterDefinitionId.IsValid())
    {
        FString SetupError;
        if (EncodeEncounterDefinitionClosure(CommandConsumers,PackageClosure,SetupError) &&
            EncodeEncounterDefinitionSources(CommandConsumers,SourceClosure,SetupError))
        {
            const auto Setup=FOGCombatActionJournal::CaptureTurnOpeningSetupReferences(*WorldStore,Before,ActiveCombatRulerId,
                GetPlayerTurnTactics(),PackageClosure,SourceClosure);
            bOpeningSetupReferencesMatch=FOGCombatActionJournal::MatchesSavedTurnOpeningSetupReferences(*WorldStore,
                Before.BattleId,ActiveCombatRulerId,WorldTick,Setup);
        }
    }
    FOGResolvedCombatAction CompleteAction;
    {
        TGuardValue<bool> Evaluation(bEvaluatingCanonicalCombatTransaction,true);
        TMap<FString,int32> Activations;
        TGuardValue<TMap<FString,int32>*> Budget(Candidate.NativeRootActivationBudget,&Activations);
        Candidate.LastNativeReactions.Reset();
        if (!SettleNativeCombatFieldObservations(Candidate,OutError) ||
            !Candidate.ValidateResolvedAction(Action,CompleteAction,OutError)) return RollbackAction();
        if (StagedProvenance==EOGTurnCommandProvenance::LocalPlayerAutoContact &&
            !Contact->IsStagedAutoCurrent(*this,Candidate,CompleteAction,false,OutError)) return RollbackAction();
        if (StagedProvenance==EOGTurnCommandProvenance::NonPlayer &&
            !Contact->IsStagedNonPlayerCurrent(*this,Candidate,CompleteAction,false,OutError)) return RollbackAction();
        if (!GroundedDecision.IsEmpty() &&
            (!Contact->StagedGrounded.Equals(GroundedDecision,ESearchCase::CaseSensitive) ||
             !FOGCombatCandidateEvaluation::MatchesReconciledFrontier(*OwnedLuminousTurnBattle,Candidate)))
        {
            OutError=TEXT("Reconciled combat facts changed the observed tactical decision. Choose again.");
            return RollbackAction();
        }
        auto ObservedReactions=MoveTemp(Candidate.LastNativeReactions); Candidate.LastNativeReactions.Reset();
        if (Contact && CompleteAction.TargetUnitIds!=Action.TargetUnitIds)
        {
            OutError=TEXT("Canonical Turn recipients changed after physical contact.");
            return RollbackAction();
        }
        if (!Candidate.ApplyResolvedAction(CompleteAction,OutError,Contact!=nullptr) ||
            !SettleNativeCombatFieldObservations(Candidate,OutError)) return RollbackAction();
        ObservedReactions.Append(MoveTemp(Candidate.LastNativeReactions)); Candidate.LastNativeReactions=MoveTemp(ObservedReactions);
    }
    if (!NativeFields.Prepare(Candidate,OutError)) return RollbackAction();
    if (bOpeningSetupReferencesMatch)
    {
        // Canonical operations run within the action and can change gear or
        // form. The last action's preflight snapshot alone is not proof.
        const auto SetupAfter=FOGCombatActionJournal::CaptureTurnOpeningSetupReferences(*WorldStore,Candidate.GetState(),
            ActiveCombatRulerId,GetPlayerTurnTactics(),PackageClosure,SourceClosure);
        bOpeningSetupReferencesMatch=FOGCombatActionJournal::MatchesSavedTurnOpeningSetupReferences(*WorldStore,
            Before.BattleId,ActiveCombatRulerId,WorldTick,SetupAfter);
    }
    bLiveSetupContinuity &= bOpeningSetupReferencesMatch && PlayerTurnSetupGeneration==CommandSetupGeneration &&
        CommandLibrary && CommandLibrary->GetRevision()==CommandDefinitionRevision;
    FOGWorldEvent ActionEvent;
    if(!FOGCombatActionJournal::BuildResolvedActionEvent(
         Before, Candidate.GetState(), CompleteAction, Candidate.GetLastNativeReactions(), ActiveCombatRulerId,
         WorldTick, ActionEvent, OutError,CommandProvenance,LastNativeBattleReceipt,bOpeningSetupReferencesMatch,bLiveSetupContinuity))
        return RollbackAction();
    if (Contact && Contact->StagedAdaptive.IsSet())
    {
        TSharedPtr<FJsonObject> ActualPayload;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ActionEvent.PayloadJson),ActualPayload) ||
            !ActualPayload.IsValid() || !Contact->StagedAdaptive->Annotate(*ActualPayload) ||
            !FJsonSerializer::Serialize(ActualPayload.ToSharedRef(),TJsonWriterFactory<>::Create(&ActionEvent.PayloadJson)))
        { OutError=TEXT("Could not bind the adaptive selection provenance to the actual committed action."); return RollbackAction(); }
    }
    if (!GroundedDecision.IsEmpty() && !FOGGroundedTurnSelection::Annotate(ActionEvent,GroundedDecision,OutError))
        return RollbackAction();
    if (Candidate.GetState().Status==EOGTurnBattleStatus::Completed)
        FOGCombatActionJournal::AnnotateManualTurnParticipation(*WorldStore,ActionEvent);
    FOGNativeBattleOutcome Outcome;
    const int64 FirstSequence=OwnedLuminousTurnBattle->GetLog().GetNextSequence();
    if (!AttachCanonicalCombatEvidence(Candidate,FirstSequence,ActionEvent,OutError) ||
        !AttachEarnedKitAdmissionEvidence(EarnedKits,ActionEvent,OutError) ||
        !AttachAuthoredPhaseRequest(Candidate,FirstSequence,ActionEvent,OutError) ||
        !WorldStore->AppendWorldEvent(ActionEvent,OutError) ||
        !FOGEquipmentGameplayService(*WorldStore,GetOptionalPackageHost()).CommitUse(EquipmentUse,ActionEvent,OutError) ||
        !FOGFactionWarService(*WorldStore).ObservePhysicalCombatReceipt(ActionEvent.EventId,WorldTick,OutError) ||
        !FOGCombatVitalityService(*WorldStore).Commit(Before,Candidate.GetState(),ActiveCombatRulerId,ActionEvent,OutError) ||
        !OGCombatIntentKnowledge::RecordObservedAction(*WorldStore, Before, ActiveCombatRulerId, CompleteAction, ActionEvent, OutError) ||
        (Candidate.GetState().Status==EOGTurnBattleStatus::Completed &&
         !FOGCombatRewardService(*WorldStore).ApplyCommittedVictory(Candidate.GetState(),ActiveCombatRulerId,ActionEvent,Outcome,OutError)) ||
        !PersistNativeEncounter(Candidate,ActiveCombatRulerId,ActionEvent,&CompleteAction,false,OutError,
            bEarnedKitsChanged?&EarnedConsumers:nullptr)) return RollbackAction();
    FOGCanonicalReadStamp ActionFinal;
    const bool bCaptureActionSetup=bLiveSetupContinuity && WorldStore->TryGetActiveTransactionReadStamp(ActionFinal);
    if (!WorldStore->CommitTransaction(OutError)) return RollbackAction();
    CaptureLiveTurnSetupWitness(Encounter,ActionFinal,CommandDefinitionRevision,CommandSetupGeneration,bCaptureActionSetup);
    *OwnedLuminousTurnBattle=MoveTemp(Candidate);
    if (bEarnedKitsChanged) ActiveEncounterDefinitionConsumers=MoveTemp(EarnedConsumers);
    LastNativeBattleOutcome=MoveTemp(Outcome);
    // Copy notifications before invoking external presentation listeners.
    const auto Reactions=OwnedLuminousTurnBattle->GetLastNativeReactions();
    const auto AcceptedState=OwnedLuminousTurnBattle->GetState();
    CommittedNativeActionIds.Add(CompleteAction.ActionId);
    for (const auto& Reaction:Reactions) if (Reaction.bExecuted) CommittedNativeActionIds.Add(Reaction.Action.ActionId);
    LastNativeBattleReceipt=ActionEvent.EventId;
    SetCommittedNativeCombatProvenance(ActionEvent,AcceptedState,&CompleteAction);
    QueueCommittedAuthoredPhaseRequest(ActionEvent);
    if (!LastNativeBattleOutcome.RewardEventIds.IsEmpty())
        if (auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
            Session && Session->BoundRulerId==ActiveCombatRulerId)
        { FString Warning; if (!Session->RefreshCanonicalProjections(Warning)) UE_LOG(LogTemp,Warning,TEXT("Rewards saved; Ruler view refresh failed: %s"),*Warning); }
    TArray<FOGResolvedCombatAction> Notifications; Notifications.Add(CompleteAction);
    for (const auto& Reaction:Reactions) if (Reaction.bExecuted)
        Notifications.Add(Reaction.Action);
    QueueNativeCombatPublication(ActionEvent,MoveTemp(Notifications),&NativeFields);
    return true;
}

bool UOGGameCoreSubsystem::ResolveOwnedLuminousRegisteredContest(
    const FOGLuminousRegisteredEffectContest& Contest,
    const FOGLuminousRegisteredEffectRemoval& RemoveExactRegisteredInstance,
    bool& bOutWon,FString& OutError)
{
    bOutWon=false;
    if (!RequireNativeCombatHandoffReady(OutError)) return false;
    if(!bCoreReady || bReleasingCanonicalRuntime ||
       !OwnedLuminousTurnBattle ||
       OwnedLuminousTurnBattle->GetState().Status!=EOGTurnBattleStatus::Running)
    {
        OutError=TEXT("No active GameCore-owned Luminous World Fantasm.");
        return false;
    }
    return OwnedLuminousTurnBattle->TryResolveLuminousRegisteredFieldContest(
        Contest,RemoveExactRegisteredInstance,bOutWon,OutError);
}

void UOGGameCoreSubsystem::SetCommittedNativeCombatProvenance(const FOGWorldEvent& Event,
    const FOGTurnBattleState& Accepted,const FOGResolvedCombatAction* Action)
{
    LastNativeCombatEvent=FOGNativeCombatEventProvenance();
    LastNativeCombatEvent.EventId=Event.EventId; LastNativeCombatEvent.BattleId=Accepted.BattleId;
    LastNativeCombatEvent.OwningRulerId=Event.PrimaryEntity;
    LastNativeCombatEvent.WorldTick=Event.WorldTick; LastNativeCombatEvent.BattleStatus=Accepted.Status;
    if (Action)
    {
        LastNativeCombatEvent.ActionId=Action->ActionId; LastNativeCombatEvent.SourceUnitId=Action->SourceUnitId;
        LastNativeCombatEvent.TargetUnitIds=Action->TargetUnitIds; LastNativeCombatEvent.SkillId=Action->SkillId;
    }
}

void UOGGameCoreSubsystem::PublishNativeAction(const FOGResolvedCombatAction& Action,
    const FOGWorldEvent& Event,const FOGTurnBattleState& Accepted)
{
    if (!bCoreReady || bReleasingCanonicalRuntime || !OwnedLuminousTurnBattle ||
        OwnedLuminousTurnBattle->GetState().BattleId!=Accepted.BattleId || ActiveCombatRulerId!=Event.PrimaryEntity) return;
    SetCommittedNativeCombatProvenance(Event,Accepted,&Action);
    OnLuminousCombatActionResolved.Broadcast(Action.SourceUnitId,Action.SkillId);
    if (bCoreReady && !bReleasingCanonicalRuntime && OwnedLuminousTurnBattle &&
        OwnedLuminousTurnBattle->GetState().BattleId==Accepted.BattleId) OnNativeCombatActionResolved.Broadcast(Action);
}
