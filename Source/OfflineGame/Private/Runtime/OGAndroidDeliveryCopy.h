#pragma once

#include "CoreMinimal.h"

#if PLATFORM_ANDROID
#include "Async/Future.h"

class UOGGameCoreSubsystem;
class FOGDeliveryApplicationReview;
class FOGLocallyInstalledPackageProvider;
struct FOGTrustedOptionalPackageInstall;
struct FOGContentId;
struct FOGPlayerRetainedRevision;

/**
 * A single Android install's cancellable byte copy, never a package
 * installer. A worker cannot publish receipts, mount or activate anything.
 * Only the canonical native provider can claim the result, while handling
 * the same freshly authenticated envelope in the same foreground review.
 */
class FOGAndroidDeliveryCopy final
{
    friend class FOGDeliveryApplicationReview;
    friend class FOGLocallyInstalledPackageProvider;
    struct FData;
    TSharedPtr<FData,ESPMode::ThreadSafe> Data;
    TFuture<bool> Worker;
    static TSharedPtr<FOGAndroidDeliveryCopy> Start(const FString& Envelope,const FString& Source,FString& Error);
    static bool RepairDraft(const FOGContentId& Id,const FOGPlayerRetainedRevision& Choice,
        bool bCreate,FString& Path);
    static TSharedPtr<FOGAndroidDeliveryCopy> StartRepair(const UOGGameCoreSubsystem& Core,const FOGContentId& Id,
        const FOGPlayerRetainedRevision& Choice,const FString& Source,FString& Error);
    bool Launch(FString& Error);
    bool CommitRepair(UOGGameCoreSubsystem& Core,const FOGContentId& Id,const FOGPlayerRetainedRevision& Choice,
        const FString& Source,bool bOwnsDraft,bool& bReleased,FString& Error);
    bool IsRetainedRepair() const;
    bool Ready() const;
    void Cancel();
    bool Commit(UOGGameCoreSubsystem& Core,const FString& Envelope,const FString& Source,
        FString& Uri,FString& Error);

    static FOGAndroidDeliveryCopy* Current();
    bool VerifiedSource(const FOGTrustedOptionalPackageInstall& Expected,const FString& Root,
        const FString& Source,FString& Hash,FString& Error) const;
    bool VerifiedDestination(FString& Destination,FString& Error) const;
    bool PrepareReceipt(const FOGTrustedOptionalPackageInstall& Expected,const FString& Root,
        const FString& Source,const FString& Destination,FString& Error);
public:
    FOGAndroidDeliveryCopy()=default;
    ~FOGAndroidDeliveryCopy();
};
#endif
