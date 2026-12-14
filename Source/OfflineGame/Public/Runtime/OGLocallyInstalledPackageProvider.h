#pragma once
#include "CoreMinimal.h"
#include "Runtime/OGOptionalPackageHost.h"

struct FOGPackagedWorldRegion;
class FJsonObject;

/**
 * Native installer decision, supplied by authored content or an authenticated installation flow.
 * NEVER construct this decision from an imported world DB, bValidated, InstallUri or ContentHash.
 */
struct OFFLINEGAME_API FOGTrustedOptionalPackageInstall
{
    FOGContentId PackageId;
    int32 Version = 1;
    FString Sha256;
    FString ManifestJson = TEXT("{}");
    int32 MountOrder = 0;
    /** Signed delivery can repair exact selected bytes, install an initial
     * revision, or advance from the exact signed reviewed baseline.
     * Retained local selection remains a separate native receipt operation. */
    bool bAuthenticatedDelivery = false;
    int32 PreviousVersion = 0;
    FString PreviousSha256;
    FString PreviousManifestSha256;
};

/** Internal native offer, recovered solely from the local installation receipt ledger. */
struct OFFLINEGAME_API FOGRetainedOptionalPackageRevision
{
    FOGContentPackageRecord Record;
    FOGTrustedOptionalPackageInstall Expected;
    bool bFilePresent=false;
};

/** Actual game package edge from the serialized Unreal cooked asset registry. */
struct OFFLINEGAME_API FOGCookedNativeReference
{
    FName Source;
    FName Target;
    bool bHard=false;
};

/** Prepared receipt migration; owned only by the canonical package-storage operation. */
struct OFFLINEGAME_API FOGOptionalPackageStorageReceiptMove
{
    FString ReceiptFilename;
    FString OriginalJson;
    FString DestinationJson;
    FString TransitionJson;
};

/**
 * Local installation authority outside the importable world DB. The default root is the platform's
 * persistent download directory. Receipts bind native-approved ID/version/manifest/SHA256 to an
 * exact normalized managed path. Callbacks borrow this object; it must outlive the physical host.
 */
class OFFLINEGAME_API FOGLocallyInstalledPackageProvider
{
public:
    explicit FOGLocallyInstalledPackageProvider(const FString& InRoot = FString());
    static FString DefaultRoot();
    FOGOptionalPackageHostCallbacks MakeCallbacks(IOGWorldStore& Store);
    bool InstallVerifiedPak(IOGWorldStore& Store, const FOGTrustedOptionalPackageInstall& Expected,
        const FString& SourcePak, FString& OutInstallUri, FString& OutError);
    /** After signature and installed-APK verification, reconcile a retried
     * delivery against the current native receipt. An empty successful URI
     * means it still needs the ordinary install/repair transaction. */
    bool ReconcileAuthenticatedDelivery(IOGWorldStore& Store,const FOGTrustedOptionalPackageInstall& Expected,
        const FString& SourcePak,FString& OutConfirmedUri,FString& OutError);
    /** Compare a distribution locator's claimed edges with the authenticated
     * manifest using the same dependency grammar as admission. For an initial
     * set, every dependency must already have been independently verified. */
    static bool VerifyDistributionOrder(const FOGTrustedOptionalPackageInstall& Expected,
        const TSharedPtr<FJsonObject>& Locator,const TMap<FOGContentId,TPair<int32,FString>>& Earlier,
        bool bSingleUpdate,FString& Error);
    bool ListRetainedRevisions(const FOGContentPackageRecord& Current,
        TArray<FOGRetainedOptionalPackageRevision>& Out,FString& Error) const;
    /** Select a retained exact revision using native receipt/bytes, without copying or changing owned World history. */
    bool RestoreVerifiedRevision(IOGWorldStore& Store,const FOGTrustedOptionalPackageInstall& Expected,
        FString& OutInstallUri,FString& OutError);
    /** File management must verify native installation provenance, not an imported URI. */
    bool ResolveVerifiedInstalledFile(IOGWorldStore& Store,const FOGContentPackageRecord& Package,
        FString& OutPath,FString& OutError);
    static bool HashFileSha256(const FString& Filename, FString& OutHash, FString& OutError);
    static bool HashFileSha256Cancellable(const FString& Filename,FString& OutHash,FString& OutError,
        TFunctionRef<bool()> ShouldCancel);
    /** Read actual Unreal registry bytes without appending them to the global asset registry.
     * Every indexed native object package needs package data and a dependency node. */
    static bool ReadCookedNativeReferences(const FString& Filename,const FString& ExpectedSha256,
        const TArray<FName>& Owned,TArray<FOGCookedNativeReference>& Out,FString& Error);
    /** Called directly by the existing package manager; legacy unreceipted files gain no trust. */
    static bool PrepareStorageMove(const FOGContentPackageRecord& Package,
        const FString& Destination, const FString& DestinationRoot,
        FOGOptionalPackageStorageReceiptMove& OutMove, FString& OutError);
    static bool CheckStorageMovePaths(const FOGContentPackageRecord& Package,
        const FString& Destination,const FString& DestinationRoot,FString& Error);
    /** Reuse only the other exact location of an already-published native
     * transition, never an arbitrary occupied storage destination. */
    static bool IsInterruptedMoveTarget(const FOGContentPackageRecord& Package,
        const FString& Destination,const FString& DestinationRoot);
    /** Verify current authority, exact managed path and bytes immediately
     * before removing the unselected side of a storage operation. */
    static bool VerifyStorageRetirement(IOGWorldStore& Store,const FOGContentPackageRecord& Selected,
        const FString& Retiring,const FString& RetiringRoot,
        const FOGOptionalPackageStorageReceiptMove* CommittedMove,FString& Error);
    static bool PublishStorageMove(const FOGOptionalPackageStorageReceiptMove& Move, FString& OutError);
    /** Narrow receipt to the committed destination before deleting original bytes. */
    static bool FinalizeStorageMove(const FOGOptionalPackageStorageReceiptMove& Move,FString& OutError);
    static bool RollbackStorageMove(const FOGOptionalPackageStorageReceiptMove& Move, FString& OutError);
private:
    struct FResidency;
    static bool HashSelectedStorage(const FOGContentPackageRecord& Record,const FString& Filename,
        FString& Hash,FString& Error);
    FString Root;
    TMap<FOGContentId, TSharedPtr<FResidency>> Residency;
    TMap<FOGContentId, TSet<FString>> VerifiedPaths;
    bool Resolve(const FOGContentPackageRecord&, FOGOptionalPackageContainer&, FString&);
    bool CheckForwardReleaseBinding(const FOGContentPackageRecord& Previous,int32 CandidateVersion,
        const FOGContentId& FirstRelease,const TArray<FOGPackagedWorldRegion>& CandidateRegions,
        const FOGOptionalPackageContainer& Evidence,FString& Error);
    bool Verify(const FOGContentPackageRecord&, FOGOptionalPackageContainer&, FString&);
    bool CanTakeOwnership(const FOGOptionalPackageContainer&, FString&) const;
    bool CanUnload(const FOGContentId&, FString&) const;
};
