#pragma once

#include "CoreMinimal.h"

#if PLATFORM_ANDROID
class UOGGameCoreSubsystem;
class IOGWorldStore;
class FOGPackageManagerService;
class FOGLocallyInstalledPackageProvider;
struct FOGContentPackageRecord;
struct FOGOptionalPackageStorageReceiptMove;

/** A single explicit storage choice. Only Pump may advance a visible review.
 * Workers hold no World, mount, signing, deletion or installation authority. */
class FOGAndroidStorageMove final
{
public:
    enum class EPhase : uint8 { Copying, Retiring, Complete, Cancelled, Unconfirmed, Deferred };
    static TSharedPtr<FOGAndroidStorageMove> Start(UOGGameCoreSubsystem& Core,
        const FOGContentPackageRecord& Reviewed,FString& Error);
    EPhase Pump(UOGGameCoreSubsystem& Core,FString& Error);
    EPhase Phase() const;
    void Cancel();
    ~FOGAndroidStorageMove();

private:
    friend class UOGGameCoreSubsystem;
    friend class FOGPackageManagerService;
    friend class FOGLocallyInstalledPackageProvider;
    struct FState;
    TUniquePtr<FState> State;
    FOGAndroidStorageMove();
    FOGAndroidStorageMove(const FOGAndroidStorageMove&)=delete;
    FOGAndroidStorageMove& operator=(const FOGAndroidStorageMove&)=delete;

    static FOGAndroidStorageMove* Current();
    static bool Matches(const FOGContentPackageRecord& A,const FOGContentPackageRecord& B);
    static bool ReadAuthority(IOGWorldStore& Store,const FOGContentPackageRecord& Record,
        FString& Raw,FString& Other,FString& OtherRoot,FString& Error);
    bool MatchLive(UOGGameCoreSubsystem& Core,FString& Error) const;
    bool FilesCurrent() const;
    bool ReadDigest(const FOGContentPackageRecord& Record,const FString& Filename,FString& Hash,FString& Error) const;
    bool SelectRoot(const FOGContentPackageRecord& Record,FName StorageClass,FString& ArtifactRoot,FString& Error) const;
    bool MatchCopy(const FOGContentPackageRecord& Record,const FString& Destination,FName StorageClass,
        bool bReusingTransition,FString& Error) const;
    bool BeforePublish(const FOGOptionalPackageStorageReceiptMove& Receipt,FString& Error);
    void Committed(const FOGContentPackageRecord& Selected);
};
#endif
