#include "UI/OGGate12NativeRulerWidget.h"
#include "World/OGWorldRegionManifest.h"
#include "Events/OGWorldEvent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGAndroidBackupDocumentBridge.h"
#include "Persistence/OGWorldStore.h"
#include "Engine/GameInstance.h"
#include "Misc/Paths.h"

namespace
{
bool IsExternalPackage(const FOGContentPackageRecord& Record)
{
    return !Record.InstallUri.IsEmpty() && !Record.InstallUri.StartsWith(TEXT("embedded:"),ESearchCase::CaseSensitive);
}

bool MatchesDisplayedPackage(const FOGContentPackageRecord& A,const FOGContentPackageRecord& B)
{
    return A.PackageId==B.PackageId && A.Version==B.Version && A.ContentHash==B.ContentHash &&
        A.ManifestJson==B.ManifestJson && A.InstallUri==B.InstallUri &&
        A.StorageClass==B.StorageClass && A.DownloadState==B.DownloadState && A.SealedState==B.SealedState &&
        A.bInstalled==B.bInstalled && A.bValidated==B.bValidated && A.bActivated==B.bActivated;
}
}

void UOGGate12NativeRulerWidget::BuildContentPackages(UOGGate12RulerSessionSubsystem& Session)
{
    VisibleContentPackages.Reset();
    if (ContentPackageRulerId!=Session.BoundRulerId)
    { ContentPackageRulerId=Session.BoundRulerId; ContentPackageFeedback.Reset(); }
    AddAction(Content,TEXT("BACK TO RECORDS"),TEXT("records/back"));
    AddMessage(Content,TEXT("CONTENT PACKAGES"),22);
    if (!ContentPackageFeedback.IsEmpty()) AddMessage(Content,ContentPackageFeedback,16);
    UGameInstance* GI=GetGameInstance();
    auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    if (!Session.IsBoundToStoredRuler() || !Store || !Store->IsOpen())
    { AddMessage(Content,TEXT("Canonical content management unavailable."),16); return; }
    AddMessage(Content,TEXT("Installed records are not proof that local bytes are available. Actions re-check native installation receipts. Deactivation preserves owned history."),15);
    TArray<FOGContentPackageRecord> Records;
    FString Error;
    if (!Store->ListContentPackageRecords(Records,Error))
    { AddMessage(Content,Error,16); return; }
    Records.Sort([](const auto& A,const auto& B){return A.PackageId.ToString()<B.PackageId.ToString();});
    for (const auto& Record:Records)
    {
        if (!Record.PackageId.IsValid() || !FOGWorldRegionManifest::IsPlayerVisible(Record,*Store,Core->GetOptionalPackageHost(),
                Core->GetCanonicalWorldTick())) continue;
        VisibleContentPackages.Add(Record.PackageId,Record);
        const FString Id=Record.PackageId.ToString();
        const bool bExternal=IsExternalPackage(Record);
        const bool bRecordedReady=Record.bInstalled && Record.bValidated &&
            Record.DownloadState==FName(TEXT("installed"));
        const FString Status=Record.bActivated?TEXT("Activation requested"):
            (bRecordedReady?TEXT("Recorded installed, inactive"):TEXT("Unavailable"));
        AddMessage(Content,FString::Printf(TEXT("%s | v%d"),*Id,Record.Version),20);
        AddMessage(Content,FString::Printf(TEXT("%s | %s"),*Status,
            bExternal?*Record.StorageClass.ToString():TEXT("Embedded / base content")),15);
        const FString* RestoreError=Core->GetDefinitionPackageRestoreFailures().Find(Record.PackageId);
        if (RestoreError) AddMessage(Content,*RestoreError,15);
        if (!bExternal) continue;
        if (Record.bActivated)
            AddAction(Content,TEXT("DEACTIVATE PACKAGE"),TEXT("package/deactivate/")+Id);
        else if (bRecordedReady)
        {
            AddAction(Content,TEXT("VERIFY & ACTIVATE"),TEXT("package/activate/")+Id);
            AddAction(Content,Record.StorageClass==FName(TEXT("managed_external"))?
                TEXT("MOVE TO LOCAL STORAGE"):TEXT("MOVE TO MANAGED STORAGE"),TEXT("package/move/")+Id);
#if PLATFORM_ANDROID
            AddAction(Content,TEXT("EXPORT VERIFIED ARTIFACT"),TEXT("package/archive/")+Id);
#endif
        }
    }
    if (VisibleContentPackages.IsEmpty()) AddMessage(Content,TEXT("No content packages available."),16);
}

void UOGGate12NativeRulerWidget::HandleContentPackageReleaseEvents(const TArray<FOGWorldEvent>& Events)
{
    // An event invalidates the displayed projection only; it is not itself
    // package authority. Rebuilding rechecks each exact canonical release.
    if (Events.ContainsByPredicate([](const FOGWorldEvent& Event)
        { return Event.EventType==TEXT("world_director.activated"); }))
        bContentPackagesRefresh=true;
}

void UOGGate12NativeRulerWidget::HandleContentPackageAction(const FString& Action,UOGGate12RulerSessionSubsystem& Session)
{
    if (bContentPackageCommandInFlight || RecordsSection!=4 ||
        Session.CurrentDestination!=EOGRulerPrimaryDestination::Records ||
        !Session.IsBoundToStoredRuler() || Session.BoundRulerId!=ContentPackageRulerId) return;
    TGuardValue<bool> InFlight(bContentPackageCommandInFlight,true);
    UGameInstance* GI=GetGameInstance();
    auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    FString Verb,IdText;
    if (!Action.Mid(8).Split(TEXT("/"),&Verb,&IdText)) return;
    const FOGContentId Id(IdText);
    const auto* Displayed=VisibleContentPackages.Find(Id);
    FOGContentPackageRecord Current;
    bool bFound=false;
    FString Error;
    if (!Store || !Store->IsOpen() || !Displayed ||
        !Store->TryReadContentPackageRecord(Id,bFound,Current,Error) || !bFound ||
        !MatchesDisplayedPackage(*Displayed,Current) || !IsExternalPackage(Current) ||
        !FOGWorldRegionManifest::IsPlayerVisible(Current,*Store,Core->GetOptionalPackageHost(),
            Core->GetCanonicalWorldTick()))
    {
        ContentPackageFeedback=Error.IsEmpty()?TEXT("Package review changed. Review the refreshed record before acting."):Error;
        BuildCurrentPage(); return;
    }
    bool bOk=false;
    if (Verb==TEXT("activate") && !Current.bActivated)
        bOk=Core->ActivateInstalledDefinitionPackage(Id,Error);
    else if (Verb==TEXT("deactivate") && Current.bActivated)
        bOk=Core->DeactivateInstalledDefinitionPackage(Id,Error);
    else if (Verb==TEXT("move") && !Current.bActivated)
    {
        const bool bExternal=Current.StorageClass!=FName(TEXT("managed_external"));
        const FString Root=FPaths::Combine(bExternal?FPaths::ProjectPersistentDownloadDir():FPaths::ProjectSavedDir(),
            TEXT("OfflineGame"),TEXT("Packages"));
        FString NewUri;
        bOk=Core->MoveInstalledPackageStorage(Id,Root,
            FName(bExternal?TEXT("managed_external"):TEXT("local_hot")),NewUri,Error);
    }
#if PLATFORM_ANDROID
    else if (Verb==TEXT("archive") && !Current.bActivated)
    {
        FString Path;
        bOk=Core->ResolveInstalledPackageFile(Id,Path,Error) &&
            FOGAndroidBackupDocumentBridge::LaunchExport(Path,
                FPaths::MakeValidFileName(IdText)+TEXT(".pak"),Error,Current.ContentHash);
    }
#endif
    else Error=TEXT("Package action no longer available.");
    ContentPackageFeedback=bOk?(Verb==TEXT("archive")?
        TEXT("Choose an archive destination in Android Files."):TEXT("Package operation completed.")):
        (Error.IsEmpty()?TEXT("Package operation was refused."):Error);
    if (bOk) RefreshFromCanonical(); else BuildCurrentPage();
}
