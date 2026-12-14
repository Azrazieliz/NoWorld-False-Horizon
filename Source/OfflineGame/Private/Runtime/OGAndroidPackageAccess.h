#pragma once

#include "CoreMinimal.h"

#if PLATFORM_ANDROID
class UOGGameCoreSubsystem;
class IOGWorldStore;
class FOGPackageDependencyOrder;
class FOGOptionalPackageHost;
class FOGLocallyInstalledPackageProvider;
struct FOGContentId;
struct FOGContentPackageRecord;

/** Exactly one explicit selection in the visible Records UI. Verification
 * workers receive only the managed file witnesses and expected digests.
 * Publication and document launch remain synchronous foreground decisions. */
class FOGAndroidPackageAccess final
{
public:
    enum class EIntent : uint8 { Activate, Export };
    enum class EPhase : uint8 { Checking, Activated, Picker, Stopped, Refused };
    static TSharedPtr<FOGAndroidPackageAccess> Start(UOGGameCoreSubsystem& Core,
        const FOGContentPackageRecord& Reviewed,EIntent Intent,const FString& Name,FString& Error);
    EIntent Intent() const;
    EPhase Pump(UOGGameCoreSubsystem& Core,FString& Error);
    void Cancel();
    ~FOGAndroidPackageAccess();

private:
    friend class UOGGameCoreSubsystem;
    friend class FOGOptionalPackageHost;
    friend class FOGLocallyInstalledPackageProvider;
    struct FState;
    TUniquePtr<FState> State;
    FOGAndroidPackageAccess();
    FOGAndroidPackageAccess(const FOGAndroidPackageAccess&)=delete;
    FOGAndroidPackageAccess& operator=(const FOGAndroidPackageAccess&)=delete;

    static FOGAndroidPackageAccess* Current();
    static bool Matches(const FOGContentPackageRecord& A,const FOGContentPackageRecord& B);
    static bool ReadAuthority(IOGWorldStore& Store,const FOGContentPackageRecord& Record,
        bool bActivate,FString& Raw,FString& Error);
    static bool ReadIntent(IOGWorldStore& Store,const FOGContentId& Id,int64& Revision,FString& Error);
    bool MatchLive(UOGGameCoreSubsystem& Core,FString& Error) const;
    bool Owns(const UOGGameCoreSubsystem& Core,const FOGContentId& Id,EIntent Requested) const;
    bool BindActivation(const FOGOptionalPackageHost& Host,const FOGContentId& Id,
        const FOGPackageDependencyOrder& Graph,bool bExplicit,FString& Error);
    bool ReadDigest(const FOGContentPackageRecord& Record,const FString& Filename,FString& Hash,FString& Error);
    bool StillCurrent(const FOGContentPackageRecord& Record,FString& Error) const;
    bool CanPublish(FString& Error) const;
};
#endif
