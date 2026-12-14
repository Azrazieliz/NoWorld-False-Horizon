#include "UI/OGContentStorageReview.h"

#if PLATFORM_ANDROID
#include "Runtime/OGApplicationLifecycleState.h"
#include "Runtime/OGPhoneWorkPressure.h"
#include "Async/Async.h"
#include "HAL/FileManager.h"
#include "HAL/ThreadSafeBool.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace OGContentStorage
{
// Only static app-owned destinations. No package record, receipt, SAF URI,
// optional mount or user-provided path participates in root selection.
struct FRoot
{
    FString Base;
    TArray<FString> Directories;
    bool bDraft=false;

    bool Bind(const FString& ProjectRoot,const TCHAR* Relative,bool bIsDraft)
    {
        if (ProjectRoot.IsEmpty()) return false;
        const FString Location=FPaths::ConvertRelativePathToFull(ProjectRoot);
        auto& Files=IFileManager::Get();
        Base=Files.ConvertToAbsolutePathForExternalAppForWrite(*Location);
        const FString Mapped=Files.ConvertToAbsolutePathForExternalAppForWrite(*FPaths::Combine(Location,Relative));
        if (Base.IsEmpty() || FPaths::IsRelative(Base)) return false;
        FString Suffix(Relative);
        if (!Mapped.Equals(FPaths::Combine(Base,Suffix),ESearchCase::CaseSensitive)) Suffix=Suffix.ToLower();
        if (!Mapped.Equals(FPaths::Combine(Base,Suffix),ESearchCase::CaseSensitive)) return false;
        Suffix.ParseIntoArray(Directories,TEXT("/"),true);
        bDraft=bIsDraft;
        return !Directories.IsEmpty();
    }

    bool Open(int& Out) const
    {
        Out=-1;
        // The engine's application root may itself use Android's volume
        // alias. Every subsequent component is a no-follow directory open.
        constexpr int Mode=O_RDONLY|O_DIRECTORY|O_CLOEXEC;
        const FTCHARToUTF8 BaseName(*Base);
        int Parent=::open(BaseName.Get(),Mode);
        if (Parent<0) return errno==ENOENT;
        for (const FString& Component:Directories)
        {
            const FTCHARToUTF8 Name(*Component);
            const int Child=::openat(Parent,Name.Get(),Mode|O_NOFOLLOW);
            const int Failure=errno;
            ::close(Parent);
            if (Child<0) return Failure==ENOENT;
            Parent=Child;
        }
        Out=Parent;
        return true;
    }
};

struct FIdentity
{
    uint64 Device=0,Inode=0;
    bool operator==(const FIdentity& Other) const
    { return Device==Other.Device && Inode==Other.Inode; }
    friend uint32 GetTypeHash(const FIdentity& Key)
    { return HashCombine(::GetTypeHash(Key.Device),::GetTypeHash(Key.Inode)); }
};

struct FStamp
{
    int64 Length=0,Changed=0,Modified=0;
    long ChangedNs=0,ModifiedNs=0;
    bool bDirectory=false,bDraft=false,bReopened=false;
    bool Same(const struct stat& S,bool bIsDraft) const
    {
        return bDraft==bIsDraft && bDirectory==static_cast<bool>(S_ISDIR(S.st_mode)) &&
            Length==S.st_size && Changed==S.st_ctim.tv_sec && ChangedNs==S.st_ctim.tv_nsec &&
            Modified==S.st_mtim.tv_sec && ModifiedNs==S.st_mtim.tv_nsec;
    }
};

struct FFrame
{
    DIR* Stream=nullptr;
    FIdentity Identity;
};

class FMeasurement
{
    TMap<FIdentity,FStamp> Seen;
    TArray<FFrame> Stack;
    FOGContentStorageReview::FSize Sizes;
    const FThreadSafeBool& Stop;
    const uint64 Budget;
    bool bConfirm=false;
    int32 Confirmed=0;

    static FIdentity Id(const struct stat& S)
    { return {static_cast<uint64>(S.st_dev),static_cast<uint64>(S.st_ino)}; }

    bool Observe(const struct stat& S,bool bDraft,bool& bFirst)
    {
        bFirst=false;
        if (!S.st_ino || S.st_size<0 || (!S_ISDIR(S.st_mode) && !S_ISREG(S.st_mode))) return false;
        const auto Key=Id(S);
        if (auto* Stamp=Seen.Find(Key))
        {
            // Multiple aliases within one area are counted once. A hard
            // link shared across unlike areas makes attribution ambiguous.
            if (!Stamp->Same(S,bDraft)) return false;
            if (bConfirm && !Stamp->bReopened)
            {
                Stamp->bReopened=true;
                ++Confirmed;
                bFirst=true;
            }
            return true;
        }
        // Do not turn an unexpectedly large local tree into an unbounded
        // inventory. Leave headroom for container growth on the next insert.
        if (bConfirm || Seen.Num()==MAX_int32 ||
            (Seen.GetAllocatedSize()+Stack.GetAllocatedSize()+sizeof(FStamp)+sizeof(FFrame))>Budget/3)
            return false;
        const bool bDirectory=S_ISDIR(S.st_mode);
        Seen.Add(Key,FStamp{S.st_size,S.st_ctim.tv_sec,S.st_mtim.tv_sec,
            S.st_ctim.tv_nsec,S.st_mtim.tv_nsec,bDirectory,bDraft,false});
        if (!bDirectory)
        {
            int64& Count=bDraft?Sizes.Drafts:Sizes.Managed;
            if (S.st_size>MAX_int64-Count) return false;
            Count+=S.st_size;
        }
        bFirst=true;
        return true;
    }

    bool Enter(int Descriptor,const FIdentity& Expected)
    {
        struct stat Opened{};
        if (::fstat(Descriptor,&Opened)!=0 || !S_ISDIR(Opened.st_mode) || !(Id(Opened)==Expected))
        { ::close(Descriptor); return false; }
        DIR* Directory=::fdopendir(Descriptor);
        if (!Directory) { ::close(Descriptor); return false; }
        Stack.Add(FFrame{Directory,Expected});
        return true;
    }

    bool Walk(const FRoot& Root)
    {
        int Descriptor=-1;
        if (!Root.Open(Descriptor)) return false;
        if (Descriptor<0) return true;
        struct stat First{};
        bool bFirst=false;
        if (::fstat(Descriptor,&First)!=0 || !S_ISDIR(First.st_mode) || !Observe(First,Root.bDraft,bFirst))
        { ::close(Descriptor); return false; }
        if (!bFirst) { ::close(Descriptor); return true; }
        if (!Enter(Descriptor,Id(First))) return false;
        ON_SCOPE_EXIT { for (const auto& Frame:Stack) ::closedir(Frame.Stream); Stack.Reset(); };
        while (!Stack.IsEmpty())
        {
            if (Stop) return false;
            const auto Top=Stack.Last();
            const int Parent=::dirfd(Top.Stream);
            if (Parent<0) return false;
            errno=0;
            const auto* Entry=::readdir(Top.Stream);
            if (!Entry)
            {
                if (errno!=0) return false;
                struct stat After{};
                const auto* Stamp=Seen.Find(Top.Identity);
                if (::fstat(Parent,&After)!=0 || !(Id(After)==Top.Identity) || !Stamp || !Stamp->Same(After,Root.bDraft))
                    return false;
                Stack.Pop();
                if (::closedir(Top.Stream)!=0) return false;
                continue;
            }
            if (!std::strcmp(Entry->d_name,".") || !std::strcmp(Entry->d_name,"..")) continue;
            struct stat Child{};
            if (::fstatat(Parent,Entry->d_name,&Child,AT_SYMLINK_NOFOLLOW)!=0 ||
                static_cast<uint64>(Child.st_dev)!=Top.Identity.Device || !Observe(Child,Root.bDraft,bFirst))
                return false;
            if (!bFirst || !S_ISDIR(Child.st_mode)) continue;
            const int ChildFd=::openat(Parent,Entry->d_name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
            if (ChildFd<0 || !Enter(ChildFd,Id(Child))) return false;
        }
        return true;
    }
public:
    FMeasurement(const FThreadSafeBool& Cancel,uint64 Bytes):Stop(Cancel),Budget(Bytes) {}
    FOGContentStorageReview::FSize Read(const TArray<FRoot>& Roots)
    {
        // Reobserve every identity, size and timestamp. This is a snapshot
        // at refresh, never a promise of isolation or a space reservation.
        for (const FRoot& Root:Roots) if (Stop || !Walk(Root)) return {};
        bConfirm=true;
        for (const FRoot& Root:Roots) if (Stop || !Walk(Root)) return {};
        if (Stop || Confirmed!=Seen.Num()) return {};
        Sizes.bComplete=true;
        return Sizes;
    }
};
}

struct FOGContentStorageReview::FState
{
    FOGApplicationLifecycleState Lifecycle;
    FDelegateHandle Background,Foreground,Deactivate,Reactivate;
    TSharedPtr<FThreadSafeBool,ESPMode::ThreadSafe> Stop;
    TFuture<FSize> Worker;
    TOptional<FSize> Observed;
    bool bChanged=false;
};

FOGContentStorageReview::FOGContentStorageReview():State(MakeUnique<FState>())
{
    State->Background=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddRaw(this,&FOGContentStorageReview::Background);
    State->Foreground=FCoreDelegates::ApplicationHasEnteredForegroundDelegate.AddRaw(this,&FOGContentStorageReview::Foreground);
    State->Deactivate=FCoreDelegates::ApplicationWillDeactivateDelegate.AddRaw(this,&FOGContentStorageReview::Deactivated);
    State->Reactivate=FCoreDelegates::ApplicationHasReactivatedDelegate.AddRaw(this,&FOGContentStorageReview::Reactivated);
}
FOGContentStorageReview::~FOGContentStorageReview()
{
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(State->Background);
    FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Remove(State->Foreground);
    FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(State->Deactivate);
    FCoreDelegates::ApplicationHasReactivatedDelegate.Remove(State->Reactivate);
    Invalidate();
}

void FOGContentStorageReview::Invalidate()
{
    if (State->Stop) *State->Stop=true;
    State->Stop.Reset();
    State->Worker={};
    State->bChanged=State->bChanged || State->Observed.IsSet();
    State->Observed.Reset();
}
void FOGContentStorageReview::Background()
{ if (State->Lifecycle.Enter(EOGApplicationSuspensionReason::Background)) Invalidate(); }
void FOGContentStorageReview::Foreground()
{ State->Lifecycle.Leave(EOGApplicationSuspensionReason::Background); }
void FOGContentStorageReview::Deactivated()
{ if (State->Lifecycle.Enter(EOGApplicationSuspensionReason::Deactivated)) Invalidate(); }
void FOGContentStorageReview::Reactivated()
{ State->Lifecycle.Leave(EOGApplicationSuspensionReason::Deactivated); }

const TOptional<FOGContentStorageReview::FSize>& FOGContentStorageReview::Read() const
{ return State->Observed; }

bool FOGContentStorageReview::Pump(bool bChanging)
{
    check(IsInGameThread());
    if (State->Lifecycle.IsSuspended()) return false;
    if (bChanging) Invalidate();
    const bool bChanged=State->bChanged;
    State->bChanged=false;
    if (bChanging || State->Observed.IsSet()) return bChanged;
    const auto Grant=FOGPhoneWorkPressure::Current();
    if (Grant.bHold)
    {
        Invalidate();
        return bChanged;
    }
    if (State->Worker.IsValid())
    {
        if (!State->Worker.IsReady()) return bChanged;
        State->Observed=State->Worker.Get();
        State->Worker={};
        State->Stop.Reset();
        return true;
    }
    TArray<OGContentStorage::FRoot> Roots;
    if (!Roots.AddDefaulted_GetRef().Bind(FPaths::ProjectPersistentDownloadDir(),TEXT("OfflineGameOptionalPackages"),false) ||
        !Roots.AddDefaulted_GetRef().Bind(FPaths::ProjectPersistentDownloadDir(),TEXT("OfflineGame/Packages"),false) ||
        !Roots.AddDefaulted_GetRef().Bind(FPaths::ProjectSavedDir(),TEXT("OfflineGame/Packages"),false) ||
        !Roots.AddDefaulted_GetRef().Bind(FPaths::ProjectSavedDir(),TEXT("OfflineGame/DeliveryStaging"),true) ||
        !Roots.AddDefaulted_GetRef().Bind(FPaths::ProjectSavedDir(),TEXT("OfflineGame/PackageIntake"),true))
    {
        State->Observed=FSize{};
        return true;
    }
    State->Stop=MakeShared<FThreadSafeBool,ESPMode::ThreadSafe>(false);
    State->Worker=Async(EAsyncExecution::ThreadPool,
        [Roots=MoveTemp(Roots),Stop=State->Stop,Bytes=Grant.WorkBytes/(Grant.bConserve?12:8)]
        { return OGContentStorage::FMeasurement(*Stop,Bytes).Read(Roots); });
    return bChanged;
}
#endif
