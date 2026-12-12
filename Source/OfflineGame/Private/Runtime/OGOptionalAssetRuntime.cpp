#include "Runtime/OGOptionalAssetRuntime.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGPackageManagerService.h"
#include "Runtime/OGOptionalPackageHost.h"
#include "Content/OGDefinitionLibrary.h"

FOGOptionalAssetRuntime::~FOGOptionalAssetRuntime()
{
    ReleaseAll();
    if (!Leases.IsEmpty() || HasPendingReleases())
        UE_LOG(LogTemp,Error,TEXT("Optional asset loader destroyed with unresolved container leases; host residency remains blocked."));
}

void FOGOptionalAssetRuntime::ReleaseContainerOrRetain(const FGuid& Lease)
{
    if (!Lease.IsValid()) return;
    FString Error;
    if (ContainerHost && ContainerHost->Release(Lease,Error))
    {
        PendingReleases.Remove(Lease);
        return;
    }
    PendingReleases.Add(Lease);
    UE_LOG(LogTemp,Error,TEXT("Optional asset lease release retained for recovery: %s"),*Error);
}

bool FOGOptionalAssetRuntime::FlushPendingReleases(FString& Reason)
{
    Reason.Reset();
    if (!IsInGameThread()) { Reason=TEXT("Optional asset releases require the game thread."); return false; }
    TArray<FGuid> Retry;
    for (const FGuid& Lease:PendingReleases) Retry.Add(Lease);
    for (const FGuid& Lease:Retry)
    {
        FString Error;
        if (!ContainerHost || !ContainerHost->Release(Lease,Error))
        {
            if (Reason.IsEmpty()) Reason=Error.IsEmpty()?TEXT("Optional container host unavailable for retained lease."):Error;
            continue;
        }
        PendingReleases.Remove(Lease);
    }
    return PendingReleases.IsEmpty();
}

bool FOGOptionalAssetRuntime::SetContainerHost(FOGOptionalPackageHost* InHost, FString& Reason)
{
    Reason.Reset();
    if (!IsInGameThread()) { Reason=TEXT("Optional container host replacement requires the game thread."); return false; }
    if (bAcquiringAsset || !Leases.IsEmpty())
    { Reason = TEXT("Finish acquisition and release optional assets before replacing their container host."); return false; }
    if (!FlushPendingReleases(Reason)) return false;
    ContainerHost = InHost;
    return true;
}

bool FOGOptionalAssetRuntime::CheckDependencies(const FOGContentId& Id, TSet<FOGContentId>& Visiting,
    TSet<FOGContentId>& Complete, bool bRequireActivated, FString& Reason) const
{
    if (Complete.Contains(Id)) return true;
    if (!Id.IsValid() || Visiting.Contains(Id)) { Reason = TEXT("Optional package ID invalid or dependency cycle."); return false; }
    bool Found = false;
    FOGContentPackageRecord Record;
    if (!Store.TryReadContentPackageRecord(Id, Found, Record, Reason)) return false;
    if (!Found || !Record.bInstalled || !Record.bValidated || Record.DownloadState != FName(TEXT("installed")) ||
        (bRequireActivated && !Record.bActivated))
    { Reason = TEXT("Optional package absent, unvalidated or inactive: ") + Id.ToString(); return false; }
    Visiting.Add(Id);
    TArray<FOGPackageDependencyRecord> Dependencies;
    if (!Store.ListPackageDependencies(Id, Dependencies, Reason)) return false;
    for (const auto& Dependency : Dependencies)
    {
        bool DepFound = false;
        FOGContentPackageRecord Dep;
        if (!Store.TryReadContentPackageRecord(Dependency.DependencyPackageId, DepFound, Dep, Reason)) return false;
        if (!DepFound || Dep.Version < Dependency.MinimumVersion)
        { Reason = TEXT("Optional dependency unavailable or too old."); return false; }
        if (!CheckDependencies(Dependency.DependencyPackageId, Visiting, Complete, bRequireActivated, Reason)) return false;
    }
    Visiting.Remove(Id); Complete.Add(Id); return true;
}

bool FOGOptionalAssetRuntime::IsAvailable(const FOGContentId& Id, FString& Reason) const
{
    Reason.Reset();
    if (!IsInGameThread()) { Reason=TEXT("Optional asset availability requires the game thread."); return false; }
    TSet<FOGContentId> Visiting, Complete;
    // This is logical availability. ActivateAndLoad separately proves actual artifact residency.
    return CheckDependencies(Id, Visiting, Complete, true, Reason);
}

bool FOGOptionalAssetRuntime::ActivateAndLoad(const FOGOptionalAssetReference& Ref, UObject*& Asset, FString& Reason)
{
    Asset = nullptr;
    Reason.Reset();
    if (!IsInGameThread()) { Reason = TEXT("Optional asset loading requires the game thread."); return false; }
    if (bAcquiringAsset) { Reason=TEXT("Optional asset acquisition cannot reenter an active acquisition."); return false; }
    TGuardValue<bool> Acquiring(bAcquiringAsset,true);
    TGuardValue<bool> Aborted(bAbortAcquisition,false);
    if (!Ref.AssetPath.IsValid()) { Reason = TEXT("Optional asset path absent."); return false; }
    TSet<FOGContentId> Visiting, Complete;
    if (!CheckDependencies(Ref.PackageId, Visiting, Complete, false, Reason)) return false;
    if (!ContainerHost)
    {
        // An absent host cannot reclassify imported external-package metadata as embedded content.
        for (const FOGContentId& Id : Complete)
        {
            bool Found = false;
            FOGContentPackageRecord Record;
            if (!Store.TryReadContentPackageRecord(Id, Found, Record, Reason)) return false;
            if (!Found || (!Record.InstallUri.IsEmpty() && !Record.InstallUri.StartsWith(TEXT("embedded:"), ESearchCase::CaseSensitive)))
            { Reason = TEXT("External optional packages require the configured trusted container host."); return false; }
        }
    }
    if (!ContainerHost && UOGDefinitionLibrary::IsOptionalBundlePath(Ref.AssetPath.GetLongPackageName()))
    { Reason=TEXT("Optional native asset paths require verified container ownership."); return false; }
    FGuid ContainerLease;
    if (ContainerHost)
    {
        // Track embedded consumers as well: deactivation/replacement must
        // never bypass a live lease simply because no external pak is needed.
        if (!ContainerHost->EnsureMounted(Ref.PackageId, ContainerLease, Reason)) return false;
    }
    else
    {
        if (Store.IsWriteTransactionActive() || !Store.BeginTransaction(Reason))
        { if (Reason.IsEmpty()) Reason=TEXT("Embedded activation requires its own transaction."); return false; }
        // Standalone embedded-only compatibility path, atomically activate the closure.
        TSet<FOGContentId> Activated;
        TFunction<bool(const FOGContentId&)> Activate = [&](const FOGContentId& Id)
        {
            if (Activated.Contains(Id)) return true;
            TArray<FOGPackageDependencyRecord> Dependencies;
            if (!Store.ListPackageDependencies(Id, Dependencies, Reason)) return false;
            for (const auto& Dep : Dependencies) if (!Activate(Dep.DependencyPackageId)) return false;
            if (!FOGPackageManagerService(Store).ActivatePackage(Id, Reason)) return false;
            Activated.Add(Id); return true;
        };
        if (!Activate(Ref.PackageId) || !Store.CommitTransaction(Reason))
        {
            FString Failure;
            if (!Store.RollbackTransaction(Failure)) Reason+=TEXT(" Activation rollback failed: ")+Failure;
            return false;
        }
    }
    // Do not let a path cached by another consumer bypass this consumer's
    // dependency lease, including an embedded-only consumer.
    if (ContainerHost && !ContainerHost->ValidateAssetAccess(ContainerLease,Ref.AssetPath,Reason))
    {
        ReleaseContainerOrRetain(ContainerLease);
        return false;
    }
    // Resolve into a local strong reference. Loading a UObject can execute
    // native callbacks; do not publish an in-flight or withdrawn asset.
    if (bAbortAcquisition)
    { ReleaseContainerOrRetain(ContainerLease); Reason=TEXT("Optional asset acquisition was released."); return false; }
    UObject* Candidate=nullptr;
    if (const auto* Existing=ResidentAssets.Find(Ref.AssetPath)) Candidate=Existing->Get();
    else Candidate=Ref.AssetPath.TryLoad();
    if (!IsValid(Candidate) || FSoftObjectPath(Candidate)!=Ref.AssetPath)
    {
        ReleaseContainerOrRetain(ContainerLease);
        Reason=TEXT("Optional asset is not locally resolvable at its exact authored path; retain logical presentation.");
        return false;
    }
    TStrongObjectPtr<UObject> Retained(Candidate);
    const bool bStillAdmitted=ContainerHost?
        ContainerHost->ValidateAssetAccess(ContainerLease,Ref.AssetPath,Reason):
        IsAvailable(Ref.PackageId,Reason);
    if (!bStillAdmitted || bAbortAcquisition || !IsValid(Retained.Get()) ||
        FSoftObjectPath(Retained.Get())!=Ref.AssetPath)
    {
        Retained.Reset();
        ReleaseContainerOrRetain(ContainerLease);
        if (Reason.IsEmpty()) Reason=TEXT("Optional native asset lost admission during loading.");
        return false;
    }
    if (!ResidentAssets.Contains(Ref.AssetPath)) ResidentAssets.Add(Ref.AssetPath,MoveTemp(Retained));
    else if (ResidentAssets.FindChecked(Ref.AssetPath).Get()!=Candidate)
    {
        Retained.Reset();
        ReleaseContainerOrRetain(ContainerLease);
        Reason=TEXT("The resident native object changed during acquisition."); return false;
    }
    FAssetLease Lease;
    Lease.PackageId = Ref.PackageId;
    Lease.ContainerLease = ContainerLease;
    Leases.FindOrAdd(Ref.AssetPath).Add(Lease);
    Asset=Candidate;
    return true;
}

bool FOGOptionalAssetRuntime::ValidateResident(const FOGOptionalAssetReference& Ref,UObject* Asset,FString& Reason) const
{
    Reason.Reset();
    if (!IsInGameThread() || !IsValid(Asset) || !Ref.AssetPath.IsValid() || FSoftObjectPath(Asset)!=Ref.AssetPath)
    { Reason=TEXT("Cached optional presentation requires the exact resident object."); return false; }
    const auto* Resident=ResidentAssets.Find(Ref.AssetPath);
    const auto* PathLeases=Leases.Find(Ref.AssetPath);
    const auto* Match=PathLeases?PathLeases->FindByPredicate(
        [&](const FAssetLease& Lease) { return Lease.PackageId==Ref.PackageId; }):nullptr;
    if (!Resident || Resident->Get()!=Asset || !Match)
    { Reason=TEXT("Cached optional presentation has no matching retained asset lease."); return false; }
    if (ContainerHost)
    {
        if (!Match->ContainerLease.IsValid())
        { Reason=TEXT("Cached optional presentation lost its verified container lease."); return false; }
        // Ownership callbacks can synchronously release this loader's
        // reference. Copy the lease identity and recheck the actual cache.
        const FGuid Witness=Match->ContainerLease;
        const TStrongObjectPtr<UObject> Retained(Asset);
        if (!ContainerHost->ValidateAssetAccess(Witness,Ref.AssetPath,Reason)) return false;
        const auto* Current=ResidentAssets.Find(Ref.AssetPath);
        const auto* CurrentLeases=Leases.Find(Ref.AssetPath);
        if (!Current || Current->Get()!=Retained.Get() || !IsValid(Retained.Get()) || !CurrentLeases ||
            !CurrentLeases->ContainsByPredicate([&](const FAssetLease& Lease)
                { return Lease.PackageId==Ref.PackageId && Lease.ContainerLease==Witness; }))
        { Reason=TEXT("Cached optional presentation was released during ownership validation."); return false; }
        return true;
    }
    // A standalone loader can only create embedded leases; enforce that
    // invariant also on reuse instead of treating optional paths as base.
    if (Match->ContainerLease.IsValid() || UOGDefinitionLibrary::IsOptionalBundlePath(Ref.AssetPath.GetLongPackageName()))
    { Reason=TEXT("Cached optional presentation requires native ownership authority."); return false; }
    return IsAvailable(Ref.PackageId,Reason);
}

void FOGOptionalAssetRuntime::Release(const FOGOptionalAssetReference& Ref)
{
    if (!IsInGameThread()) { UE_LOG(LogTemp,Error,TEXT("Optional asset release requires the game thread.")); return; }
    FString RetryError; FlushPendingReleases(RetryError);
    TArray<FAssetLease>* PathLeases = Leases.Find(Ref.AssetPath);
    if (!PathLeases) return;
    const int32 Index = PathLeases->IndexOfByPredicate([&](const FAssetLease& Lease) { return Lease.PackageId == Ref.PackageId; });
    if (Index == INDEX_NONE) return;
    const FGuid ContainerLease = (*PathLeases)[Index].ContainerLease;
    PathLeases->RemoveAt(Index);
    if (PathLeases->IsEmpty()) { Leases.Remove(Ref.AssetPath); ResidentAssets.Remove(Ref.AssetPath); }
    // Drop our strong asset reference before releasing its physical-container lease.
    ReleaseContainerOrRetain(ContainerLease);
}

void FOGOptionalAssetRuntime::ReleaseAll()
{
    if (!IsInGameThread()) { UE_LOG(LogTemp,Error,TEXT("Optional asset shutdown requires the game thread.")); return; }
    // A synchronous loading/ownership callback may request a full release.
    // The pending acquisition must release its own not-yet-published lease.
    if (bAcquiringAsset) bAbortAcquisition=true;
    FString RetryError; FlushPendingReleases(RetryError);
    ResidentAssets.Reset();
    for (const auto& Path : Leases)
        for (const FAssetLease& Lease : Path.Value)
            ReleaseContainerOrRetain(Lease.ContainerLease);
    Leases.Reset();
}
