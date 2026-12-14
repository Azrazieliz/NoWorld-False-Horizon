#include "Runtime/OGOptionalPackageHost.h"

#include "HAL/FileManager.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Paths.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGAndroidPackageAccess.h"
#include "Runtime/OGPackageDependencyOrder.h"
#include "Runtime/OGPackageManagerService.h"
#include "World/OGWorldRegionManifest.h"

FOGOptionalPackageHost::FOGOptionalPackageHost(IOGWorldStore& InStore, FOGOptionalPackageHostCallbacks InCallbacks,
    TFunction<int64()> InReadCanonicalWorldTick)
    : Store(InStore), Callbacks(MoveTemp(InCallbacks)), ReadCanonicalWorldTick(MoveTemp(InReadCanonicalWorldTick)) {}

#if WITH_DEV_AUTOMATION_TESTS
FOGOptionalPackageHost::FOGOptionalPackageHost(IOGWorldStore& InStore,
    FOGOptionalPackageHostCallbacks InCallbacks, FOGOptionalPackageEngineAdapter InTestEngine)
    : TestEngine(MakeUnique<FOGOptionalPackageEngineAdapter>(MoveTemp(InTestEngine))),
      Store(InStore), Callbacks(MoveTemp(InCallbacks)) {}
#endif

bool FOGOptionalPackageHost::RequiresProductionMountEvidence() const
{
#if WITH_DEV_AUTOMATION_TESTS
    // Only the explicit isolated engine adapter can substitute a mount
    // witness. It is not available in a production build.
    if (TestEngine) return false;
#endif
    return true;
}

bool FOGOptionalPackageHost::BackendAvailable() const
{
#if WITH_DEV_AUTOMATION_TESTS
    if (TestEngine) return TestEngine->IsAvailable && TestEngine->IsAvailable() && TestEngine->Mount && TestEngine->Unmount;
#endif
    return FCoreDelegates::MountPak.IsBound() && FCoreDelegates::OnUnmountPak.IsBound();
}
bool FOGOptionalPackageHost::MountContainer(const FOGContentId& Id, const FOGOptionalPackageContainer& Container)
{
#if WITH_DEV_AUTOMATION_TESTS
    if (TestEngine) return TestEngine->Mount && TestEngine->Mount(Container.Filename, Container.MountOrder);
#endif
    if (!FCoreDelegates::MountPak.IsBound()) return false;
    IPakFile* Pak = FCoreDelegates::MountPak.Execute(Container.Filename, Container.MountOrder);
    if (Pak && Callbacks.DidMount) Callbacks.DidMount(Id, Container, Pak);
    return Pak != nullptr;
}
bool FOGOptionalPackageHost::UnmountContainer(const FString& Filename)
{
#if WITH_DEV_AUTOMATION_TESTS
    if (TestEngine) return TestEngine->Unmount && TestEngine->Unmount(Filename);
#endif
    return FCoreDelegates::OnUnmountPak.IsBound() && FCoreDelegates::OnUnmountPak.Execute(Filename);
}

bool FOGOptionalPackageHost::HasReceiptAuthoredFirstReleaseBinding(const FOGContentPackageRecord& Record) const
{
    return IsInGameThread() && !bMutatingResidency && Record.PackageId.IsValid() &&
        Callbacks.HasReceiptAuthoredFirstReleaseBinding &&
        Callbacks.HasReceiptAuthoredFirstReleaseBinding(Record);
}

bool FOGOptionalPackageHost::AuthenticateExternalDeclaration(const FOGContentPackageRecord& Record,FString& Error) const
{
    Error.Reset();
    if (!IsInGameThread() || bMutatingResidency || !Record.PackageId.IsValid() ||
        !Record.bInstalled || !Record.bValidated || Record.DownloadState!=FName(TEXT("installed")) ||
        !Callbacks.UsesContainer || !Callbacks.ResolveContainer || !Callbacks.UsesContainer(Record))
    { Error=TEXT("A ready external installation declaration is required."); return false; }
    FOGOptionalPackageContainer Container;
    if (!Callbacks.ResolveContainer(Record,Container,Error)) return false;
    if (Container.Format!=FName(TEXT("pak")) || FPaths::GetExtension(Container.Filename).ToLower()!=TEXT("pak") ||
        Container.Filename.IsEmpty() || FPaths::IsRelative(Container.Filename) ||
        Container.VerificationIdentity.IsEmpty() || Container.MountOrder<0 || Container.MountOrder>100)
    { Error=TEXT("External installation declaration lacks exact supported container provenance."); return false; }
    return true;
}

bool FOGOptionalPackageHost::ResolveAndVerify(const FOGContentPackageRecord& Record,
    FOGOptionalPackageContainer& Container, int64 WorldTick, FString& Error)
{
    if (!Callbacks.UsesContainer || !Callbacks.ResolveContainer || !Callbacks.VerifyArtifact ||
        !Callbacks.CanTakeOwnership || !Callbacks.CanUnload)
    { Error = TEXT("Optional package host requires trusted resolution, artifact verification and safe-unload callbacks."); return false; }
    if (!Callbacks.UsesContainer(Record))
    {
        if (Callbacks.HasReceiptAuthoredFirstReleaseBinding &&
            Callbacks.HasReceiptAuthoredFirstReleaseBinding(Record))
        { Error=TEXT("A Director-bound map requires its authenticated external installation."); return false; }
        Container.Format = FName(TEXT("embedded"));
        Container.VerificationIdentity = TEXT("host-embedded");
        return true;
    }
    if (RequiresProductionMountEvidence() &&
        (!Callbacks.DidMount || !Callbacks.DidUnmount || !Callbacks.StillPhysicallyMounted ||
         !Callbacks.ConfirmsPhysicalMountAbsent || !Callbacks.AdmitContent || !Callbacks.WithdrawContent))
    { Error=TEXT("External native content requires physical mount and registry publication authority."); return false; }
    if (!Callbacks.ResolveContainer(Record, Container, Error)) return false;
    // Existing optional presentation loaders have no independent gameplay
    // clock. Reuse this host's live canonical owner instead of treating a
    // released map dependency as permanently sealed on that path.
    if (WorldTick<0 && ReadCanonicalWorldTick && Container.DirectorFirstReleaseContentId.IsValid())
        WorldTick=ReadCanonicalWorldTick();
    if (!FOGWorldRegionManifest::HasCommittedFirstRelease(
            Store,Container.DirectorFirstReleaseContentId,WorldTick,Error)) return false;
    const FString Extension = FPaths::GetExtension(Container.Filename).ToLower();
    if (Container.Format != FName(TEXT("pak")) || Extension != TEXT("pak"))
    { Error = TEXT("This host supports .pak containers only; IoStore .utoc/.ucas mounting is unsupported."); return false; }
    if (Container.Filename.IsEmpty() || FPaths::IsRelative(Container.Filename) ||
        Container.VerificationIdentity.IsEmpty() || Container.MountOrder < 0 || Container.MountOrder > 100)
    { Error = TEXT("Container needs an absolute trusted path, verification identity and valid authored mount order."); return false; }
    Container.Filename = FPaths::ConvertRelativePathToFull(Container.Filename);
    FPaths::NormalizeFilename(Container.Filename);
    if (!IFileManager::Get().FileExists(*Container.Filename))
    { Error = TEXT("Optional container is absent; keep logical character/world state."); return false; }
    // bValidated/ContentHash are imported metadata, not proof that these bytes are approved.
    return Callbacks.VerifyArtifact(Record, Container, Error);
}

namespace
{
// Temporary, membership-only index over this request's inspected claims.
// Borrow the immutable path strings until the first mount, rather than
// repeatedly copying every file name for each pair of archives. A hash
// collision is not a claim collision: always compare the complete keys.
struct FScopedPakClaims
{
    struct FFileClaim { const FOGContentId* Owner; const FString* Path; };
    TMap<FName,const FOGContentId*> Packages;
    TMultiMap<uint32,FFileClaim> Files;

    bool Check(const FOGContentId& Owner,const FOGOptionalPackageContainer& Container,bool bIndex,FString& Error)
    {
        for (const auto& Name:Container.ClaimedObjectPackages)
        {
            if (const auto* Existing=Packages.Find(Name))
            {
                if (**Existing!=Owner)
                { Error=TEXT("Optional containers claim the same native package: ")+Name.ToString(); return false; }
            }
            else if (bIndex) Packages.Add(Name,&Owner);
        }
        for (const auto& Path:Container.ClaimedFiles)
        {
            const FString Canonical=Path.ToLower();
            const uint32 Hash=GetTypeHash(Canonical);
            bool bPresent=false;
            for (auto It=Files.CreateConstKeyIterator(Hash);It;++It)
            {
                const auto& Other=It.Value();
                if (Other.Path->ToLower()!=Canonical) continue;
                if (*Other.Owner!=Owner)
                { Error=TEXT("Optional containers claim the same native file: ")+Path; return false; }
                bPresent=true;
                break;
            }
            if (bIndex && !bPresent) Files.Add(Hash,FFileClaim{&Owner,&Path});
        }
        return true;
    }
};
}

bool FOGOptionalPackageHost::Acquire(const FOGContentId& Id, FGuid& OutLease, FString& Error, int64 WorldTick)
{
    return AcquireInternal(Id,OutLease,Error,WorldTick,false);
}
bool FOGOptionalPackageHost::AcquireForUser(const FOGContentId& Id,FGuid& OutLease,FString& Error,int64 WorldTick)
{
    return AcquireInternal(Id,OutLease,Error,WorldTick,true);
}
bool FOGOptionalPackageHost::AcquireInternal(const FOGContentId& Id,FGuid& OutLease,FString& Error,
    int64 WorldTick,bool bExplicitUserRequest)
{
    OutLease.Invalidate();
    Error.Reset();
    if (bExplicitUserRequest && WorldTick<0)
    { Error=TEXT("Explicit activation requires the current canonical World tick."); return false; }
    if (!IsInGameThread()) { Error = TEXT("Optional container operations require the game thread."); return false; }
    if (bMutatingResidency) { Error = TEXT("Optional residency mutation cannot reenter an active lifecycle operation."); return false; }
    FOGCanonicalReadStamp VerifiedSource;
    if (!Store.TryGetCanonicalReadStamp(VerifiedSource))
    { Error=TEXT("Optional publication and activation must own their outermost transaction."); return false; }
    TGuardValue<bool> Mutating(bMutatingResidency,true);
    FOGPackageDependencyOrder Graph;
    if (!Graph.Read(Store,&Id,FOGPackageDependencyOrder::EPolicy::Available,Error)) return false;
    const auto& Ordered=Graph.Records();
#if PLATFORM_ANDROID
    auto* const Foreground=FOGAndroidPackageAccess::Current();
    if (Foreground && !Foreground->BindActivation(*this,Id,Graph,bExplicitUserRequest,Error)) return false;
#endif
    const auto StillCurrent=[&]()
    {
        FOGCanonicalReadStamp Now;
        if (Store.TryGetCanonicalReadStamp(Now) && Now==VerifiedSource) return true;
        Error=TEXT("Canonical state changed during optional package verification and publication.");
        return false;
    };
    TArray<FOGOptionalPackageContainer> Containers;
    FOGPackageManagerService Intent(Store);
    bool bClearRootCutoff=false;
    // Verify the entire closure before mounting any file or changing activation.
    for (const FOGContentPackageRecord& Record : Ordered)
    {
        // All ordinary, dependency and automatic mounts honor explicit
        // user withdrawal. Only an explicit selection of this exact root may
        // lift its own cutoff, and only on a successful activation commit.
        bool bSuppressed=false; int64 DecisionTick=-1;
        if (!Intent.ReadUserActivationCutoff(Record.PackageId,bSuppressed,DecisionTick,Error)) return false;
        if (bSuppressed && (!bExplicitUserRequest || Record.PackageId!=Id))
        { Error=TEXT("Optional package explicitly deactivated by the user: ")+Record.PackageId.ToString(); return false; }
        bClearRootCutoff |= bSuppressed && Record.PackageId==Id;
        // A Director-bound package can also enter through another package's
        // dependency closure, including startup definition restoration.
        FOGOptionalPackageContainer Container;
        if (!ResolveAndVerify(Record, Container, WorldTick, Error)) return false;
        for (const auto& Existing : Mounted)
        {
            if (!Container.Filename.IsEmpty() && Existing.Key != Record.PackageId && FPaths::IsSamePath(Existing.Value.Container.Filename, Container.Filename))
            { Error = TEXT("Two package identities cannot own the same mounted container."); return false; }
        }
        for (const FOGOptionalPackageContainer& Previous : Containers)
        {
            if (!Container.Filename.IsEmpty() && FPaths::IsSamePath(Previous.Filename, Container.Filename))
            { Error = TEXT("Dependency closure assigns one container to multiple package identities."); return false; }
        }
        if (const FMounted* Existing = Mounted.Find(Record.PackageId))
        {
            if (Existing->LeaseCount<0 || Existing->LeaseCount==MAX_int32)
            { Error=TEXT("Native consumer lease count exhausted or invalid."); return false; }
            if (Existing->Container.Format!=TEXT("embedded") && Callbacks.StillPhysicallyMounted &&
                !Callbacks.StillPhysicallyMounted(Record.PackageId,Existing->Container.Filename))
            { Error=TEXT("Verified package mount is no longer present in the engine."); return false; }
            if (!FOGPackageDependencyOrder::SameInstallation(Existing->Record,Record) ||
                !Existing->Container.VerificationIdentity.Equals(Container.VerificationIdentity,ESearchCase::CaseSensitive) ||
                !FPaths::IsSamePath(Existing->Container.Filename, Container.Filename) ||
                Existing->Container.Format != Container.Format ||
                Existing->Container.MountOrder != Container.MountOrder ||
                Existing->Container.ClaimedObjectPackages!=Container.ClaimedObjectPackages ||
                Existing->Container.ClaimedFiles!=Container.ClaimedFiles)
            { Error = TEXT("Mounted package changed; release consumers and unmount before reloading."); return false; }
            const auto& CurrentDependencies=Graph.Edges(Record.PackageId);
            if (CurrentDependencies.Num() != Existing->Dependencies.Num())
            { Error = TEXT("Mounted package dependency graph changed; release and reload it."); return false; }
            for (const auto& Dependency : CurrentDependencies)
            {
                const int32* MountedMinimum = Existing->Dependencies.Find(Dependency.DependencyPackageId);
                if (!MountedMinimum || *MountedMinimum != Dependency.MinimumVersion)
                { Error = TEXT("Mounted package dependency requirements changed; release and reload it."); return false; }
            }
        }
        Containers.Add(MoveTemp(Container));
    }
    {
        FScopedPakClaims Claims;
        for (int32 I=0;I<Containers.Num();++I)
            if (!Claims.Check(Ordered[I].PackageId,Containers[I],true,Error)) return false;
        // Unrelated resident packages do not grant this request any
        // claims; only check for intersection with the selected closure.
        for (const auto& Existing:Mounted)
            if (!Claims.Check(Existing.Key,Existing.Value.Container,false,Error)) return false;
    }
#if PLATFORM_ANDROID
    if (Foreground && !Foreground->CanPublish(Error)) return false;
#endif
    if (!StillCurrent()) return false;
    TArray<FOGContentId> NewlyMounted;
    TArray<FOGContentId> NewlyAdmitted;
    auto Rollback=[&]()
    {
        RollbackContent(NewlyAdmitted,Error);
        RollbackMounts(NewlyMounted,Error);
        return false;
    };
    for (int32 Index = 0; Index < Ordered.Num(); ++Index)
    {
        const auto& Record = Ordered[Index];
        const bool bAlreadyMounted=Mounted.Contains(Record.PackageId);
        if (!bAlreadyMounted)
        {
        const auto& Dependencies=Graph.Edges(Record.PackageId);
        const bool bEmbedded = Containers[Index].Format == FName(TEXT("embedded"));
        if (!bEmbedded && !Callbacks.CanTakeOwnership(Containers[Index], Error))
        { return Rollback(); }
        if (!bEmbedded && !BackendAvailable())
        { Error = TEXT("Engine pak mount/unmount backend is unavailable on this host."); return Rollback(); }
        if (!StillCurrent()) return Rollback();
#if PLATFORM_ANDROID
        if (Foreground && !Foreground->StillCurrent(Record,Error)) return Rollback();
#endif
        if (!bEmbedded && !MountContainer(Record.PackageId, Containers[Index]))
        { Error = TEXT("Engine rejected optional pak mount."); return Rollback(); }
        FMounted Entry;
        Entry.Record = Record;
        Entry.Container = MoveTemp(Containers[Index]);
        for (const auto& Dependency : Dependencies) Entry.Dependencies.Add(Dependency.DependencyPackageId,Dependency.MinimumVersion);
        Mounted.Add(Record.PackageId, MoveTemp(Entry));
        MountSequence.Add(Record.PackageId);
        NewlyMounted.Add(Record.PackageId);
        }
        auto& Entry=Mounted.FindChecked(Record.PackageId);
        const auto& Admission=bAlreadyMounted?Containers[Index]:Entry.Container;
        if (Entry.Container.Format!=TEXT("embedded") && Callbacks.StillPhysicallyMounted &&
            !Callbacks.StillPhysicallyMounted(Record.PackageId,Entry.Container.Filename))
        { Error=TEXT("The engine did not retain the exact newly mounted package."); return Rollback(); }
        if (!Entry.bContentAdmitted && Callbacks.AdmitContent && Admission.Format!=FName(TEXT("embedded")))
        {
            if (!Callbacks.WithdrawContent)
            { Error=TEXT("Optional content publication requires a withdrawal callback."); return Rollback(); }
            TArray<FOGContentId> Allowed;
            if (!StillCurrent() || !Graph.ProvidersFor(Record.PackageId,Allowed,Error)) return Rollback();
            if (!Callbacks.AdmitContent(Record,Admission,Allowed,Error)) return Rollback();
            Entry.bContentAdmitted=true;
            NewlyAdmitted.Add(Record.PackageId);
        }
    }
    // A later admission callback can invalidate an earlier dependency's
    // native residency. Recheck the whole closure before logical activation.
    for (const auto& Record:Ordered)
    {
        const auto& Entry=Mounted.FindChecked(Record.PackageId);
        if (Entry.Container.Format==TEXT("embedded")) continue;
        if ((RequiresProductionMountEvidence() && (!Entry.bContentAdmitted || !Callbacks.StillPhysicallyMounted)) ||
            (Callbacks.StillPhysicallyMounted && !Callbacks.StillPhysicallyMounted(Record.PackageId,Entry.Container.Filename)))
        { Error=TEXT("Package activation lost its admitted native dependency closure."); return Rollback(); }
    }
    // Resolver, mount and admission callbacks may reach runtime services. Never
    // activate a newer canonical record using older verified container evidence.
    if (!StillCurrent()) return Rollback();
    if (!Store.BeginTransaction(Error)) { return Rollback(); }
    FOGCanonicalReadStamp LockedSource;
    if (!Store.TryGetActiveTransactionReadStamp(LockedSource) ||
        LockedSource.DatabaseEpoch!=VerifiedSource.DatabaseEpoch ||
        LockedSource.DataVersion!=VerifiedSource.DataVersion ||
        LockedSource.LocalChanges!=VerifiedSource.LocalChanges)
    {
        Error=TEXT("Canonical state changed before optional package activation acquired its write lock.");
        FString RollbackError;
        Store.RollbackTransaction(RollbackError);
        if (!RollbackError.IsEmpty()) Error+=TEXT(" Store rollback: ")+RollbackError;
        return Rollback();
    }
    FOGPackageManagerService Manager(Store);
    if (!Manager.ActivateVerifiedClosure(Graph,Error) ||
        (bClearRootCutoff && !Manager.SetUserActivationCutoff(Id,false,WorldTick,Error)) ||
#if PLATFORM_ANDROID
        (Foreground && !Foreground->CanPublish(Error)) ||
#endif
        !Store.CommitTransaction(Error))
    {
        FString RollbackError;
        Store.RollbackTransaction(RollbackError);
        if (!RollbackError.IsEmpty()) Error += TEXT(" Store rollback: ") + RollbackError;
        return Rollback();
    }
    TArray<FOGContentId> Closure;
    for (const auto& Record : Ordered)
    {
        ++Mounted.FindChecked(Record.PackageId).LeaseCount;
        Closure.Add(Record.PackageId);
    }
    OutLease = FGuid::NewGuid();
    Leases.Add(OutLease, MoveTemp(Closure));
    return true;
}

bool FOGOptionalPackageHost::AcquirePublishedConsumer(const FOGContentId& Id,FGuid& OutLease,FString& Error)
{
    return AcquirePublishedConsumerInternal(Id,OutLease,Error,false);
}
bool FOGOptionalPackageHost::AcquirePublishedConsumerInternal(const FOGContentId& Id,FGuid& OutLease,
    FString& Error,bool bActionTransaction)
{
    OutLease.Invalidate(); Error.Reset();
    const auto ReadScope=[&](FOGCanonicalReadStamp& OutStamp)
    {
        return bActionTransaction?Store.TryGetActiveTransactionReadStamp(OutStamp):
            Store.TryGetCanonicalReadStamp(OutStamp);
    };
    FOGCanonicalReadStamp Stamp;
    if (!IsInGameThread() || bMutatingResidency || Store.IsWriteTransactionActive()!=bActionTransaction ||
        !ReadScope(Stamp))
    { Error=TEXT("Published consumers require stable residency in their authorized read scope."); return false; }
    // A physical mount witness is a callback. Keep it from reentering
    // residency mutation while the exact installed snapshot is checked.
    TGuardValue<bool> Mutating(bMutatingResidency,true);
    FOGPackageDependencyOrder Graph;
    if (!Graph.Read(Store,&Id,FOGPackageDependencyOrder::EPolicy::Available,Error)) return false;
    const auto& Ordered=Graph.Records();
    for (const auto& Record:Ordered)
    {
        const auto* Existing=Mounted.Find(Record.PackageId);
        if (!Existing || !Record.bActivated || !FOGPackageDependencyOrder::SameInstallation(Existing->Record,Record) ||
            (Existing->Container.Format!=TEXT("embedded") && !Existing->bContentAdmitted))
        { Error=TEXT("Published consumer does not have the exact active verified snapshot."); return false; }
        if (Existing->Container.Format!=TEXT("embedded") && Callbacks.StillPhysicallyMounted &&
            !Callbacks.StillPhysicallyMounted(Record.PackageId,Existing->Container.Filename))
        { Error=TEXT("Published consumer requires its existing physical engine mount."); return false; }
        const auto& Edges=Graph.Edges(Record.PackageId);
        if (Edges.Num()!=Existing->Dependencies.Num())
        { Error=TEXT("Published consumer dependency graph changed."); return false; }
        for (const auto& Edge:Edges)
        {
            const int32* Minimum=Existing->Dependencies.Find(Edge.DependencyPackageId);
            if (!Minimum || *Minimum!=Edge.MinimumVersion)
            { Error=TEXT("Published consumer dependency requirements changed."); return false; }
        }
        // Every member is the exact snapshot verified at initial admission.
        // This path is not a new verification or installation decision.
        if (Existing->LeaseCount<0 || Existing->LeaseCount==MAX_int32)
        { Error=TEXT("Native consumer lease count exhausted."); return false; }
    }
    FOGCanonicalReadStamp After;
    if (Store.IsWriteTransactionActive()!=bActionTransaction || !ReadScope(After) || After!=Stamp)
    { Error=TEXT("Canonical package snapshot changed during published consumer acquisition."); return false; }
    TArray<FOGContentId> Closure;
    for (const auto& Record:Ordered)
    { ++Mounted.FindChecked(Record.PackageId).LeaseCount; Closure.Add(Record.PackageId); }
    OutLease=FGuid::NewGuid();
    Leases.Add(OutLease,MoveTemp(Closure)); return true;
}

bool FOGOptionalPackageHost::ReadLiveLeaseClosure(const FGuid& Lease,TArray<FOGContentId>& Out,FString& Error) const
{
    Out.Reset();
    if (!Lease.IsValid()) return true; // Embedded-only proof has no optional residency.
    const auto* Closure=Leases.Find(Lease);
    if (!Closure) { Error=TEXT("Unknown package consumer lease."); return false; }
    // A witness is a callback; do not hold a pointer to a lease it could release.
    Out=*Closure;
    for (const auto& Id:Out)
    {
        const auto* Item=Mounted.Find(Id);
        if (!Item || Item->LeaseCount<=0)
        { Error=TEXT("Consumer package snapshot is unavailable."); return false; }
        if (Item->Container.Format!=TEXT("embedded") && RequiresProductionMountEvidence() &&
            (!Item->bContentAdmitted || !Callbacks.StillPhysicallyMounted))
        { Error=TEXT("Consumer package lost its native publication or mount authority."); return false; }
        if (Item->Container.Format!=TEXT("embedded") && Callbacks.StillPhysicallyMounted)
        {
            const FString Filename=Item->Container.Filename;
            if (!Callbacks.StillPhysicallyMounted(Id,Filename))
            { Error=TEXT("Consumer package lease no longer has its exact engine mount."); return false; }
        }
        if (!Leases.Contains(Lease))
        { Error=TEXT("Consumer package lease was released during validation."); return false; }
    }
    return true;
}

bool FOGOptionalPackageHost::ValidateLeaseResidency(const FGuid& Lease,FString& Error) const
{
    Error.Reset();
    if (!IsInGameThread() || bMutatingResidency || !Lease.IsValid())
    { Error=TEXT("Live native residency requires a stable package lease."); return false; }
    TArray<FOGContentId> Closure;
    return ReadLiveLeaseClosure(Lease,Closure,Error);
}

bool FOGOptionalPackageHost::DescribeLease(const FGuid& Lease,TArray<FOGContentPackageRecord>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (!IsInGameThread() || bMutatingResidency)
    { Error=TEXT("Cannot describe a package lease during residency mutation."); return false; }
    if (!Lease.IsValid()) { Error=TEXT("Unknown package consumer lease."); return false; }
    TArray<FOGContentId> Closure;
    if (!ReadLiveLeaseClosure(Lease,Closure,Error)) return false;
    for (const auto& Id:Closure) Out.Add(Mounted.FindChecked(Id).Record);
    return true;
}

bool FOGOptionalPackageHost::Release(const FGuid& Lease, FString& Error)
{
    Error.Reset();
    if (!IsInGameThread()) { Error = TEXT("Optional container operations require the game thread."); return false; }
    const TArray<FOGContentId>* Closure = Leases.Find(Lease);
    if (!Closure) { Error = TEXT("Unknown or already released optional container lease."); return false; }
    // Release is intentionally allowed during publication/withdrawal callbacks: existing
    // consumers may drop their references, but cannot change the mounted graph. Validate
    // the whole closure before changing any count.
    for (const FOGContentId& Id : *Closure)
    {
        const FMounted* Entry = Mounted.Find(Id);
        if (!Entry || Entry->LeaseCount <= 0)
        { Error = TEXT("Optional lease residency invariant failed; retain the lease for recovery."); return false; }
    }
    for (const FOGContentId& Id : *Closure) --Mounted.FindChecked(Id).LeaseCount;
    Leases.Remove(Lease);
    return true;
}

bool FOGOptionalPackageHost::ValidateAssetAccess(const FGuid& Lease,const FSoftObjectPath& Path,FString& Error) const
{
    Error.Reset();
    if (!IsInGameThread() || bMutatingResidency)
    { Error=TEXT("Asset access requires a stable game-thread package closure."); return false; }
    if (!Callbacks.ValidateAssetAccess)
    { Error=TEXT("No verified native ownership authority for this consumer."); return false; }
    TArray<FOGContentId> Closure;
    const FGuid Witness=Lease;
    if (!ReadLiveLeaseClosure(Witness,Closure,Error) ||
        !Callbacks.ValidateAssetAccess(Closure,Path,Error)) return false;
    if (Witness.IsValid() && !Leases.Contains(Witness))
    { Error=TEXT("Consumer package lease was released during ownership validation."); return false; }
    return true;
}

bool FOGOptionalPackageHost::ValidateContentFileAccess(const FGuid& Lease,const FString& Path,
    bool bRequireOwned,FString& Error) const
{
    Error.Reset();
    if (!IsInGameThread() || bMutatingResidency)
    { Error=TEXT("Content file access requires a stable game-thread package closure."); return false; }
    if (!Callbacks.ValidateContentFileAccess)
    { Error=TEXT("No verified native ownership authority for this consumer."); return false; }
    TArray<FOGContentId> Closure;
    const FGuid Witness=Lease;
    if (!ReadLiveLeaseClosure(Witness,Closure,Error) ||
        !Callbacks.ValidateContentFileAccess(Closure,Path,bRequireOwned,Error)) return false;
    if (Witness.IsValid() && !Leases.Contains(Witness))
    { Error=TEXT("Consumer package lease was released during ownership validation."); return false; }
    return true;
}
bool FOGOptionalPackageHost::CollectAffectedPackages(const FOGContentId& Id,
    TSet<FOGContentId>& Affected,bool bRequireRegistered,FString& Error) const
{
    Affected.Reset();
    if (!Id.IsValid()) { Error=TEXT("Invalid package lifecycle target."); return false; }
    if (bRequireRegistered)
    {
        FOGContentPackageRecord Record;
        bool Found=false;
        if (!Store.TryReadContentPackageRecord(Id,Found,Record,Error)) return false;
        if (!Found || Record.PackageId!=Id)
        { Error=TEXT("Package lifecycle target is not registered."); return false; }
    }
    // Consider both current logical edges and the exact resident snapshot.
    // A changed/imported graph must not hide an older mounted dependent.
    TMap<FOGContentId,TArray<FOGContentId>> ResidentParents;
    for (const auto& Pair:Mounted)
        for (const auto& Edge:Pair.Value.Dependencies)
            ResidentParents.FindOrAdd(Edge.Key).Add(Pair.Key);
    TArray<FOGContentId> Pending{Id};
    Affected.Add(Id);
    while (!Pending.IsEmpty())
    {
        const FOGContentId Current=Pending.Pop(EAllowShrinking::No);
        TArray<FOGContentId> Parents;
        if (!Store.ListPackageDependentIds(Current,Parents,Error)) return false;
        if (const auto* Resident=ResidentParents.Find(Current)) Parents.Append(*Resident);
        for (const auto& Parent:Parents)
        {
            if (Affected.Contains(Parent)) continue;
            Affected.Add(Parent);
            Pending.Add(Parent);
        }
    }
    return true;
}

bool FOGOptionalPackageHost::RestorePublication(const FOGContentId& Id,int64 WorldTick,FString& Error)
{
    auto* Entry=Mounted.Find(Id);
    if (!Entry) { Error=TEXT("The withdrawn native package disappeared."); return false; }
    if (Entry->bContentAdmitted) return true;
    if (!Callbacks.AdmitContent || !Callbacks.WithdrawContent || !Callbacks.ResolveContainer)
    { Error=TEXT("Missing reversible optional registry restoration authority."); return false; }
    FOGCanonicalReadStamp Before;
    if (!Store.TryGetCanonicalReadStamp(Before))
    { Error=TEXT("Registry restoration requires a confirmed committed canonical package snapshot."); return false; }
    FOGPackageDependencyOrder Graph;
    TArray<FOGContentId> Allowed;
    if (!Graph.Read(Store,&Id,FOGPackageDependencyOrder::EPolicy::ActivePrerequisites,Error) ||
        !Graph.ProvidersFor(Id,Allowed,Error)) return false;
    if (WorldTick<0 && ReadCanonicalWorldTick) WorldTick=ReadCanonicalWorldTick();
    FOGPackageManagerService Intent(Store);
    // A failed withdrawal cannot publish over a changed receipt, grant an
    // unrelated sibling, or promote a dependency which failed restoration.
    // Use the same dependency-first order as the original admission.
    const auto CanRestore=[&]()
    {
        for (const auto& Current:Graph.Records())
        {
            const auto* Resident=Mounted.Find(Current.PackageId);
            if (!Resident || !Current.bActivated ||
                !FOGPackageDependencyOrder::SameInstallation(Current,Resident->Record))
            { Error=TEXT("Cannot restore a different or inactive canonical installation."); return false; }
            const auto& Edges=Graph.Edges(Current.PackageId);
            if (Edges.Num()!=Resident->Dependencies.Num())
            { Error=TEXT("Cannot restore publication across a changed dependency graph."); return false; }
            for (const auto& Edge:Edges)
            {
                const int32* Minimum=Resident->Dependencies.Find(Edge.DependencyPackageId);
                if (!Minimum || *Minimum!=Edge.MinimumVersion)
                { Error=TEXT("Cannot restore changed package dependency requirements."); return false; }
            }
            bool Suppressed=false;
            int64 DecisionTick=-1;
            if (!Intent.ReadUserActivationCutoff(Current.PackageId,Suppressed,DecisionTick,Error)) return false;
            if (Suppressed)
            { Error=TEXT("A user-disabled dependency cannot be restored implicitly."); return false; }
            const auto& Existing=Resident->Container;
            if (Existing.Format==TEXT("embedded")) continue;
            if ((Current.PackageId!=Id && !Resident->bContentAdmitted) ||
                (RequiresProductionMountEvidence() && !Callbacks.StillPhysicallyMounted) ||
                (Callbacks.StillPhysicallyMounted && !Callbacks.StillPhysicallyMounted(Current.PackageId,Existing.Filename)))
            { Error=TEXT("Cannot restore publication without the exact resident dependency set."); return false; }
            FOGOptionalPackageContainer Approved;
            if (!Callbacks.ResolveContainer(Current,Approved,Error) ||
                !Approved.VerificationIdentity.Equals(Existing.VerificationIdentity,ESearchCase::CaseSensitive) ||
                !FPaths::IsSamePath(Approved.Filename,Existing.Filename) ||
                Approved.Format!=Existing.Format || Approved.MountOrder!=Existing.MountOrder ||
                Approved.DirectorFirstReleaseContentId!=Existing.DirectorFirstReleaseContentId ||
                Approved.bRequireBaseClosure!=Existing.bRequireBaseClosure ||
                !Approved.CookedRegistryFile.Equals(Existing.CookedRegistryFile,ESearchCase::CaseSensitive) ||
                !Approved.CookedRegistrySha256.Equals(Existing.CookedRegistrySha256,ESearchCase::CaseSensitive) ||
                !Approved.BaseRegistrySha256.Equals(Existing.BaseRegistrySha256,ESearchCase::CaseSensitive))
            { if (Error.IsEmpty()) Error=TEXT("The retained installation receipt changed during withdrawal."); return false; }
            if (!FOGWorldRegionManifest::HasCommittedFirstRelease(
                    Store,Existing.DirectorFirstReleaseContentId,WorldTick,Error)) return false;
        }
        FOGCanonicalReadStamp Now;
        if (!Store.TryGetCanonicalReadStamp(Now) || Now!=Before)
        { Error=TEXT("The canonical package snapshot changed during registry restoration."); return false; }
        return true;
    };
    if (!CanRestore() || !Callbacks.AdmitContent(Entry->Record,Entry->Container,Allowed,Error)) return false;
    Entry->bContentAdmitted=true;
    if (CanRestore()) return true;
    FString Failure;
    if (Callbacks.WithdrawContent(Id,Failure)) Entry->bContentAdmitted=false;
    else Error+=TEXT(" Could not withdraw the changed native publication: ")+Failure;
    return false;
}

bool FOGOptionalPackageHost::Deactivate(const FOGContentId& Id,FString& Error)
{
    return DeactivateInternal(Id,Error,-1,false);
}
bool FOGOptionalPackageHost::DeactivateForUser(const FOGContentId& Id,FString& Error,int64 WorldTick)
{
    return DeactivateInternal(Id,Error,WorldTick,true);
}
bool FOGOptionalPackageHost::DeactivateInternal(const FOGContentId& Id,FString& Error,int64 WorldTick,
    bool bExplicitUserRequest)
{
    Error.Reset();
    if (bExplicitUserRequest && WorldTick<0)
    { Error=TEXT("Explicit deactivation requires the current canonical World tick."); return false; }
    if (!IsInGameThread() || bMutatingResidency || Store.IsWriteTransactionActive())
    { Error=TEXT("Package deactivation needs a stable game-thread lifecycle and its own transaction."); return false; }
    TGuardValue<bool> Mutating(bMutatingResidency,true);
    FOGCanonicalReadStamp Reviewed;
    if (!Store.TryGetCanonicalReadStamp(Reviewed))
    { Error=TEXT("Cannot establish package dependency custody for withdrawal."); return false; }
    TSet<FOGContentId> Affected;
    if (!CollectAffectedPackages(Id,Affected,true,Error)) return false;
    for (const auto& Key:Affected)
        if (const auto* Entry=Mounted.Find(Key); Entry && Entry->LeaseCount!=0)
        { Error=TEXT("Release live package consumers before deactivation: ")+Key.ToString(); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    TArray<FOGContentId> Withdrawn;
    const auto Rollback=[&]()
    {
        FString Failure;
        if (!Store.RollbackTransaction(Failure) || Store.IsWriteTransactionActive())
        {
            Error+=TEXT(" Canonical rollback could not be confirmed; native publication remains withdrawn. ")+Failure;
            return false;
        }
        // Restore dependency definitions before dependent publications. If a
        // native restoration fails, keep the exact containers tracked and
        // explicitly report the recovery requirement rather than discard bytes.
        for (int32 I=Withdrawn.Num()-1;I>=0;--I)
        {
            Failure.Reset();
            if (!RestorePublication(Withdrawn[I],WorldTick,Failure)) Error+=TEXT(" Registry restoration failed: ")+Failure;
        }
        return false;
    };
    // Persist the authoritative logical transition in an enclosing transaction.
    // No outer caller may later roll it back beneath the registry.
    FOGCanonicalReadStamp Locked;
    if (!Store.TryGetActiveTransactionReadStamp(Locked) || Locked.DatabaseEpoch!=Reviewed.DatabaseEpoch ||
        Locked.DataVersion!=Reviewed.DataVersion || Locked.LocalChanges!=Reviewed.LocalChanges)
    { Error=TEXT("Package withdrawal dependencies changed before the write lock."); return Rollback(); }
    FOGPackageManagerService Manager(Store);
    TSet<FOGContentId> Visited;
    if (!Manager.DeactivateVerifiedClosure(Id,Visited,Error)) return Rollback();
    if (bExplicitUserRequest && !Manager.SetUserActivationCutoff(Id,true,WorldTick,Error)) return Rollback();
    // A mounted snapshot can still contain dependents whose logical edges
    // have since changed. Invalidate those records as well.
    for (const auto& Key:Affected)
    {
        if (Visited.Contains(Key)) continue;
        bool Found=false; FOGContentPackageRecord Record;
        if (!Store.TryReadContentPackageRecord(Key,Found,Record,Error)) return Rollback();
        if (Found && Record.bActivated && !Manager.DeactivateVerifiedClosure(Key,Visited,Error)) return Rollback();
    }
    FOGCanonicalReadStamp WithdrawalSource;
    if (!Store.TryGetActiveTransactionReadStamp(WithdrawalSource))
    { Error=TEXT("Cannot establish package withdrawal transaction custody."); return Rollback(); }
    for (int32 I=MountSequence.Num()-1;I>=0;--I)
    {
        const auto& Key=MountSequence[I];
        if (!Affected.Contains(Key)) continue;
        auto& Entry=Mounted.FindChecked(Key);
        if (!Entry.bContentAdmitted) continue;
        if (!Callbacks.WithdrawContent || !Callbacks.WithdrawContent(Key,Error))
        { if (Error.IsEmpty()) Error=TEXT("Optional registry withdrawal failed."); return Rollback(); }
        Entry.bContentAdmitted=false;
        Withdrawn.Add(Key);
        FOGCanonicalReadStamp AfterCallback;
        // Publication callbacks may notify runtime observers. Their changes
        // cannot join the package service's canonical state transition.
        if (!Store.TryGetActiveTransactionReadStamp(AfterCallback) || AfterCallback!=WithdrawalSource)
        { Error=TEXT("Canonical state changed during optional package withdrawal."); return Rollback(); }
    }
    if (!Store.CommitTransaction(Error)) return Rollback();
    return true;
}

bool FOGOptionalPackageHost::RetireInactive(const FOGContentId& Id,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || bMutatingResidency || Store.IsWriteTransactionActive())
    { Error=TEXT("Package replacement needs a stable game-thread lifecycle."); return false; }
    TGuardValue<bool> Mutating(bMutatingResidency,true);
    FOGCanonicalReadStamp Before;
    if (!Store.TryGetCanonicalReadStamp(Before))
    { Error=TEXT("Cannot establish a stable retirement scope."); return false; }
    TSet<FOGContentId> Affected;
    if (!CollectAffectedPackages(Id,Affected,false,Error)) return false;
    // Do not partially retire a dependency graph while any target remains
    // activated or leased. Logical deactivation is a separate explicit action.
    for (const auto& Key:Affected)
    {
        bool Found=false; FOGContentPackageRecord Record;
        if (!Store.TryReadContentPackageRecord(Key,Found,Record,Error)) return false;
        if (Found && Record.bActivated)
        { Error=TEXT("Deactivate the package and its dependents before replacement: ")+Key.ToString(); return false; }
        if (const auto* Entry=Mounted.Find(Key); Entry && (Entry->LeaseCount!=0 || Entry->bContentAdmitted))
        { Error=TEXT("Release and withdraw optional consumers before replacement: ")+Key.ToString(); return false; }
    }
    const auto Order=MountSequence;
    for (int32 I=Order.Num()-1;I>=0;--I)
    {
        if (!Affected.Contains(Order[I])) continue;
        FOGCanonicalReadStamp Current;
        if (!Store.TryGetCanonicalReadStamp(Current) || Before!=Current)
        { Error=TEXT("Package dependencies changed during retirement."); return false; }
        if (!UnmountInternal(Order[I],Error)) return false;
    }
    FOGCanonicalReadStamp After;
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("Package retirement lost its canonical read scope."); return false; }
    return true;
}

bool FOGOptionalPackageHost::Unmount(const FOGContentId& Id, FString& Error)
{
    Error.Reset();
    if (!IsInGameThread()) { Error = TEXT("Optional container operations require the game thread."); return false; }
    if (bMutatingResidency) { Error = TEXT("Optional residency mutation cannot reenter an active lifecycle operation."); return false; }
    TGuardValue<bool> Mutating(bMutatingResidency,true);
    return UnmountInternal(Id,Error);
}

bool FOGOptionalPackageHost::UnmountInternal(const FOGContentId& Id,FString& Error)
{
    FMounted* Entry = Mounted.Find(Id);
    if (!Entry) return true;
    if (Entry->LeaseCount != 0) { Error = TEXT("Optional container is still leased by a consumer."); return false; }
    for (const auto& Other : Mounted)
    {
        if (Other.Key != Id && Other.Value.Dependencies.Contains(Id))
        { Error = TEXT("Unmount optional dependents before their dependency."); return false; }
    }
    // Withdraw registry-owned references before proving physical unload safety.
    // If streaming/UObjects retain the mounted bytes, keep residency tracked;
    // a later Acquire re-admits the exact manifest before granting a lease.
    if (Entry->bContentAdmitted)
    {
        if (!Callbacks.WithdrawContent || !Callbacks.WithdrawContent(Id,Error)) return false;
        Entry->bContentAdmitted=false;
    }
    if (!Callbacks.CanUnload || !Callbacks.CanUnload(Id, Error)) return false;
    if (Entry->Container.Format != FName(TEXT("embedded")) &&
        !UnmountContainer(Entry->Container.Filename) &&
        (!Callbacks.ConfirmsPhysicalMountAbsent ||
            !Callbacks.ConfirmsPhysicalMountAbsent(Id,Entry->Container.Filename)))
    { Error = TEXT("Engine rejected optional container unmount; residency remains tracked."); return false; }
    if (Entry->Container.Format != FName(TEXT("embedded")) && Callbacks.DidUnmount) Callbacks.DidUnmount(Id);
    Mounted.Remove(Id);
    MountSequence.Remove(Id);
    // Logical activation and character/world records are independent of physical residency.
    return true;
}

bool FOGOptionalPackageHost::UnmountAll(FString& Error)
{
    Error.Reset();
    if (!IsInGameThread()) { Error = TEXT("Optional container operations require the game thread."); return false; }
    if (bMutatingResidency) { Error = TEXT("Optional residency mutation cannot reenter an active lifecycle operation."); return false; }
    TGuardValue<bool> Mutating(bMutatingResidency,true);
    if (HasOutstandingLeases()) { Error = TEXT("Release optional consumers before host shutdown."); return false; }
    const TArray<FOGContentId> Order = MountSequence;
    for (int32 Index = Order.Num() - 1; Index >= 0; --Index)
        if (!UnmountInternal(Order[Index], Error)) return false;
    return true;
}

void FOGOptionalPackageHost::RollbackContent(const TArray<FOGContentId>& NewlyAdmitted,FString& Error)
{
    for (int32 I=NewlyAdmitted.Num()-1;I>=0;--I)
    {
        auto* Entry=Mounted.Find(NewlyAdmitted[I]);
        if (!Entry || !Entry->bContentAdmitted) continue;
        // A failed dependent withdrawal leaves its published definitions
        // live. Retain the dependency publication as well until a safe retry.
        bool bPublishedDependent=false;
        TSet<FOGContentId> Seen;
        TArray<FOGContentId> Pending{NewlyAdmitted[I]};
        while (!Pending.IsEmpty() && !bPublishedDependent)
        {
            const FOGContentId Current=Pending.Pop();
            if (Seen.Contains(Current)) continue;
            Seen.Add(Current);
            for (const auto& Other:Mounted)
                if (Other.Value.Dependencies.Contains(Current))
                {
                    if (Other.Value.bContentAdmitted) { bPublishedDependent=true; break; }
                    Pending.Add(Other.Key);
                }
        }
        if (bPublishedDependent)
        { Error+=TEXT(" Definition rollback retained a published dependency."); continue; }
        FString WithdrawalError;
        if (Callbacks.WithdrawContent && Callbacks.WithdrawContent(NewlyAdmitted[I],WithdrawalError))
            Entry->bContentAdmitted=false;
        else Error+=TEXT(" Definition withdrawal failed: ")+WithdrawalError;
    }
}
void FOGOptionalPackageHost::RollbackMounts(const TArray<FOGContentId>& New, FString& Error)
{
    for (int32 Index = New.Num() - 1; Index >= 0; --Index)
    {
        FString CleanupError;
        if (!UnmountInternal(New[Index], CleanupError)) Error += TEXT(" Mount rollback retained residency: ") + CleanupError;
    }
}

bool FOGOptionalPackageHost::Reload(const FOGContentId& Id, FGuid& OutLease, FString& Error, int64 WorldTick)
{
    OutLease.Invalidate();
    if (!Unmount(Id, Error)) return false;
    return Acquire(Id, OutLease, Error, WorldTick);
}

bool FOGOptionalPackageHost::IsMounted(const FOGContentId& Id) const { return Mounted.Contains(Id); }
bool FOGOptionalPackageHost::DescribeDeactivationImpact(const FOGContentId& Id,TArray<FOGContentId>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (!IsInGameThread() || bMutatingResidency || Store.IsWriteTransactionActive())
    { Error=TEXT("Package impact inspection requires a stable read scope."); return false; }
    TSet<FOGContentId> Affected;
    FOGCanonicalReadStamp Before,After;
    if (!Store.TryGetCanonicalReadStamp(Before))
    { Error=TEXT("Cannot establish a stable package impact review."); return false; }
    if (!CollectAffectedPackages(Id,Affected,true,Error)) return false;
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("Package dependencies changed during impact review."); return false; }
    Out=Affected.Array();
    Out.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    return true;
}
bool FOGOptionalPackageHost::DescribeMountedPackage(const FOGContentId& Id,FOGOptionalPackageResidency& Out) const
{
    Out=FOGOptionalPackageResidency();
    if (!IsInGameThread() || bMutatingResidency) return false;
    const auto* Native=Mounted.Find(Id);
    if (!Native) return false;
    // Native witnesses are callbacks. Retain the identity across the callback
    // and reacquire the map entry before reading its current fields.
    const FString Filename=Native->Container.Filename;
    const FString Verification=Native->Container.VerificationIdentity;
    const bool bEmbedded=Native->Container.Format==FName(TEXT("embedded"));
    const bool bPhysicallyPresent=bEmbedded || (Callbacks.StillPhysicallyMounted &&
        Callbacks.StillPhysicallyMounted(Id,Filename));
    Native=Mounted.Find(Id);
    if (!Native || bMutatingResidency || !Native->Container.Filename.Equals(Filename,ESearchCase::CaseSensitive) ||
        !Native->Container.VerificationIdentity.Equals(Verification,ESearchCase::CaseSensitive)) return false;
    Out.Record=Native->Record;
    Out.bContentAdmitted=Native->bContentAdmitted;
    Out.bPhysicalResidencyConfirmed=bPhysicallyPresent;
    Out.ActiveLeaseCount=Native->LeaseCount;
    Out.RequiredPackages=Native->Dependencies;
    // Stat only the native host's retained, previously admitted filename. Never
    // follow an imported package URI or claim this measurement verifies bytes.
    if (Native->Container.Format==FName(TEXT("pak")) && !Native->Container.Filename.IsEmpty())
    {
        const int64 Size=IFileManager::Get().FileSize(*Native->Container.Filename);
        if (Size>=0) Out.FileSizeBytes=Size;
    }
    return true;
}

bool FOGOptionalPackageHost::RequiresContainer(const FOGContentId& Id, bool& Required, FString& Error) const
{
    Required = false;
    Error.Reset();
    if (!Callbacks.UsesContainer) { Error = TEXT("Optional host has no trusted installation authority."); return false; }
    bool Found = false;
    FOGContentPackageRecord Record;
    if (!Store.TryReadContentPackageRecord(Id, Found, Record, Error)) return false;
    if (!Found) { Error = TEXT("Unknown optional package."); return false; }
    Required = Callbacks.UsesContainer(Record);
    return true;
}
