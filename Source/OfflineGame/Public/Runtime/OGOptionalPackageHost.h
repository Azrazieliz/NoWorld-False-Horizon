#pragma once

#include "CoreMinimal.h"
#include "UObject/SoftObjectPath.h"
#include "Runtime/OGPackageReportManagementRecords.h"

class IOGWorldStore;
class IPakFile;

/** Read-only observation of an already mounted native snapshot. This is not
 * installation or activation authority and never re-verifies or loads content. */
struct OFFLINEGAME_API FOGOptionalPackageResidency
{
    FOGContentPackageRecord Record;
    bool bContentAdmitted=false;
    bool bPhysicalResidencyConfirmed=false;
    int32 ActiveLeaseCount=0;
    TMap<FOGContentId,int32> RequiredPackages;
    TOptional<int64> FileSizeBytes;
};

/** Authored host resolution. Package JSON is never itself a mount instruction. */
struct OFFLINEGAME_API FOGOptionalPackageContainer
{
    FString Filename;
    FName Format = FName(TEXT("pak"));
    int32 MountOrder = 0;
    FString VerificationIdentity;
    /** Complete verified native object-package names, including unadvertised/transitive assets. */
    TArray<FName> ClaimedObjectPackages;
    /** Every normalized full file path in the verified, unpruned container index. */
    TArray<FString> ClaimedFiles;
    /** Optional exact cooked registry evidence, resolved from the trusted manifest. */
    FString CookedRegistryFile;
    FString CookedRegistrySha256;
    FString BaseRegistrySha256;
    /** Exact authenticated optional content release association, never a package activation request. */
    FOGContentId DirectorFirstReleaseContentId;
    /** A v2 delivery requires complete runtime base-package edges, not only direct ownership. */
    bool bRequireBaseClosure=false;
};

struct OFFLINEGAME_API FOGOptionalPackageHostCallbacks
{
    /** Trusted installation authority distinguishes an external container from embedded/base-game content. */
    TFunction<bool(const FOGContentPackageRecord&)> UsesContainer;
    /** Authenticate the exact external declaration against installation provenance, without mounting. */
    TFunction<bool(const FOGContentPackageRecord&, FOGOptionalPackageContainer&, FString&)> ResolveContainer;
    /** Opacity veto only: an existing receipt names a first-release binding even if imported metadata omits it. */
    TFunction<bool(const FOGContentPackageRecord&)> HasReceiptAuthoredFirstReleaseBinding;
    /** Verify actual bytes, then replace manifest-only claims with the complete inspected index. */
    TFunction<bool(const FOGContentPackageRecord&, FOGOptionalPackageContainer&, FString&)> VerifyArtifact;
    /** Reject a container already mounted by engine startup or a different owner. */
    TFunction<bool(const FOGOptionalPackageContainer&, FString&)> CanTakeOwnership;
    /** Must account for loaded UObjects, streaming requests and references outside the optional loader. */
    TFunction<bool(const FOGContentId&, FString&)> CanUnload;
    /** Production residency observers retain the actual engine pak so external IO references are visible. */
    TFunction<void(const FOGContentId&, const FOGOptionalPackageContainer&, IPakFile*)> DidMount;
    TFunction<void(const FOGContentId&)> DidUnmount;
    /** A production borrow must still refer to the engine mount present after admission. */
    TFunction<bool(const FOGContentId&,const FString&)> StillPhysicallyMounted;
    /** Positive backend absence; unlike !StillPhysicallyMounted this must not mean unavailable evidence. */
    TFunction<bool(const FOGContentId&,const FString&)> ConfirmsPhysicalMountAbsent;
    /** Publish only manifest-declared definitions after verified physical mounting. */
    TFunction<bool(const FOGContentPackageRecord&,const FOGOptionalPackageContainer&,
        const TArray<FOGContentId>&,FString&)> AdmitContent;
    TFunction<bool(const FOGContentId&,FString&)> WithdrawContent;
    /** Resolve native direct asset ownership against the actual mounted closure, not imported metadata. */
    TFunction<bool(const TArray<FOGContentId>&,const FSoftObjectPath&,FString&)> ValidateAssetAccess;
    /** Raw authored content has the same exact mounted-file ownership as native objects. */
    TFunction<bool(const TArray<FOGContentId>&,const FString&,bool,FString&)> ValidateContentFileAccess;
};

#if WITH_DEV_AUTOMATION_TESTS
/** Isolated physical-engine seam for regression fixtures; never changes process-global delegates. */
struct FOGOptionalPackageEngineAdapter
{
    TFunction<bool()> IsAvailable;
    TFunction<bool(const FString&, int32)> Mount;
    TFunction<bool(const FString&)> Unmount;
};
#endif

/**
 * Physical optional-content host; canonical package management remains the activation authority.
 * Own one instance per process. Game-thread-only. Release asset references before container leases.
 * UnmountAll must succeed before destroying/replacing the host. No destructor silently unmounts assets.
 * Loose/base-game assets use the existing optional loader and do not require this bridge.
 */
class OFFLINEGAME_API FOGOptionalPackageHost
{
public:
    FOGOptionalPackageHost(IOGWorldStore& InStore, FOGOptionalPackageHostCallbacks InCallbacks,
        TFunction<int64()> InReadCanonicalWorldTick = {});
#if WITH_DEV_AUTOMATION_TESTS
    FOGOptionalPackageHost(IOGWorldStore& InStore, FOGOptionalPackageHostCallbacks InCallbacks,
        FOGOptionalPackageEngineAdapter InTestEngine);
#endif
    bool Acquire(const FOGContentId& PackageId, FGuid& OutLease, FString& OutError, int64 WorldTick=-1);
    /** Explicit root selection may clear its persisted user cutoff, but not a dependency's. */
    bool AcquireForUser(const FOGContentId& PackageId,FGuid& OutLease,FString& Error,int64 WorldTick);
    bool DeactivateForUser(const FOGContentId& PackageId,FString& Error,int64 WorldTick);
    /** Borrow an already verified, published, canonically active native snapshot.
     * Never mount, activate, reverify files or republish definitions in a hot consumer path. */
    bool AcquirePublishedConsumer(const FOGContentId& PackageId,FGuid& OutLease,FString& OutError);
    bool RequiresContainer(const FOGContentId& PackageId, bool& OutRequired, FString& OutError) const;
    /** Declaration provenance only: no residency, activation, or byte-verification grant. */
    bool AuthenticateExternalDeclaration(const FOGContentPackageRecord& Record,FString& OutError) const;
    bool HasReceiptAuthoredFirstReleaseBinding(const FOGContentPackageRecord& Record) const;
    bool EnsureMounted(const FOGContentId& PackageId, FGuid& OutLease, FString& OutError)
    { return Acquire(PackageId, OutLease, OutError); }
    bool Release(const FGuid& Lease, FString& OutError);
    /** Verify ongoing native residency without copying retained package metadata. */
    bool ValidateLeaseResidency(const FGuid& Lease,FString& Error) const;
    /** Read the exact verified snapshot retained by an existing consumer, including dependencies. */
    bool DescribeLease(const FGuid& Lease,TArray<FOGContentPackageRecord>& Out,FString& Error) const;
    /** Invalid lease means an embedded-only consumer, with no external package authority. */
    bool ValidateAssetAccess(const FGuid& Lease,const FSoftObjectPath& Path,FString& OutError) const;
    bool ValidateContentFileAccess(const FGuid& Lease,const FString& Path,bool bRequireOwned,FString& OutError) const;
    /** Withdraw definitions and logically deactivate this package and its dependents.
     * Live consumers block the operation; physical residency may remain until safe retirement. */
    bool Deactivate(const FOGContentId& PackageId,FString& OutError);
    /** Installation/storage replacement may proceed only after all affected packages are inactive
     * and their mounted containers have been safely retired. */
    bool RetireInactive(const FOGContentId& PackageId,FString& OutError);
    bool Unmount(const FOGContentId& PackageId, FString& OutError);
    bool UnmountAll(FString& OutError);
    bool Reload(const FOGContentId& PackageId, FGuid& OutLease, FString& OutError, int64 WorldTick=-1);
    bool IsMounted(const FOGContentId& PackageId) const;
    bool DescribeMountedPackage(const FOGContentId& PackageId,FOGOptionalPackageResidency& Out) const;
    /** Read the same logical and retained dependency closure used by deactivation.
     * Discovery and name disclosure remain the caller's separate responsibility. */
    bool DescribeDeactivationImpact(const FOGContentId& PackageId,TArray<FOGContentId>& Out,FString& Error) const;
    bool HasOutstandingLeases() const { return !Leases.IsEmpty(); }
    bool HasMountedContainers() const { return !Mounted.IsEmpty(); }
private:
    friend class UOGDefinitionLibrary;
    bool AcquirePublishedConsumerInternal(const FOGContentId& PackageId,FGuid& OutLease,
        FString& Error,bool bActionTransaction);
    struct FMounted
    {
        FOGContentPackageRecord Record;
        FOGOptionalPackageContainer Container;
        TMap<FOGContentId,int32> Dependencies;
        int32 LeaseCount = 0;
        bool bContentAdmitted = false;
    };
    bool AcquireInternal(const FOGContentId&,FGuid&,FString&,int64,bool bExplicitUserRequest);
    bool DeactivateInternal(const FOGContentId&,FString&,int64,bool bExplicitUserRequest);
    bool BuildClosure(const FOGContentId&, TSet<FOGContentId>& Visiting,
        TSet<FOGContentId>& Complete, TArray<FOGContentPackageRecord>& Ordered, FString&);
    bool ReadLiveLeaseClosure(const FGuid& Lease,TArray<FOGContentId>& Out,FString& Error) const;
    bool ResolveAndVerify(const FOGContentPackageRecord&, FOGOptionalPackageContainer&, int64 WorldTick, FString&);
    // Only the guarded public lifecycle operations and their rollback may change mounted residency.
    bool UnmountInternal(const FOGContentId&, FString&);
    bool CollectAffectedPackages(const FOGContentId&,TSet<FOGContentId>&,bool bRequireRegistered,FString&) const;
    bool RestorePublication(const FOGContentId&,FString&);
    bool bMutatingResidency = false;
    void RollbackMounts(const TArray<FOGContentId>& NewlyMounted, FString& InOutError);
    void RollbackContent(const TArray<FOGContentId>& NewlyAdmitted,FString& InOutError);
    bool BackendAvailable() const;
    bool RequiresProductionMountEvidence() const;
    bool MountContainer(const FOGContentId&, const FOGOptionalPackageContainer&);
    bool UnmountContainer(const FString&);
#if WITH_DEV_AUTOMATION_TESTS
    TUniquePtr<FOGOptionalPackageEngineAdapter> TestEngine;
#endif
    IOGWorldStore& Store;
    FOGOptionalPackageHostCallbacks Callbacks;
    TFunction<int64()> ReadCanonicalWorldTick;
    TMap<FOGContentId, FMounted> Mounted;
    TMap<FGuid, TArray<FOGContentId>> Leases;
    TArray<FOGContentId> MountSequence;
};
