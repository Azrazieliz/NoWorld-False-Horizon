#include "Runtime/OGDeliveryApplicationReview.h"

#if PLATFORM_ANDROID
#include "Runtime/OGApplicationLifecycleState.h"
#include "Runtime/OGAndroidDeliveryCopy.h"
#include "Android/AndroidApplication.h"
#include "Android/AndroidJNI.h"
#include "Async/Async.h"
#include "HAL/ThreadSafeBool.h"
#include "IPlatformCrypto.h"
#include "Misc/CoreDelegates.h"
#include "Misc/ScopeExit.h"
#include "PlatformCryptoTypes.h"

#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdlib>

namespace OGDeliveryApplication
{
struct FWitness
{
    FString Path;
    struct stat Stamp{};

    bool Matches(const struct stat& Candidate) const
    {
        return S_ISREG(Candidate.st_mode) && Stamp.st_dev==Candidate.st_dev &&
            Stamp.st_ino==Candidate.st_ino && Stamp.st_uid==Candidate.st_uid &&
            Stamp.st_size==Candidate.st_size && Stamp.st_size>0 &&
            Stamp.st_mtim.tv_sec==Candidate.st_mtim.tv_sec && Stamp.st_mtim.tv_nsec==Candidate.st_mtim.tv_nsec &&
            Stamp.st_ctim.tv_sec==Candidate.st_ctim.tv_sec && Stamp.st_ctim.tv_nsec==Candidate.st_ctim.tv_nsec;
    }
    bool StillCurrent() const
    {
        struct stat Current{};
        return ::lstat(TCHAR_TO_UTF8(*Path),&Current)==0 && Matches(Current);
    }
    bool Capture()
    {
        check(IsInGameThread());
        JNIEnv* Env=FAndroidApplication::GetJavaEnv();
        if (!Env || !FJavaWrapper::GameActivityThis) return false;
        const jmethodID Method=FJavaWrapper::FindMethod(Env,FJavaWrapper::GameActivityClassID,
            "AndroidThunkJava_OGInstalledBaseApkPath","()Ljava/lang/String;",true);
        if (!Method || Env->ExceptionCheck())
        { if (Env->ExceptionCheck()) Env->ExceptionClear(); return false; }
        jstring Result=static_cast<jstring>(Env->CallObjectMethod(FJavaWrapper::GameActivityThis,Method));
        if (!Result || Env->ExceptionCheck())
        { if (Env->ExceptionCheck()) Env->ExceptionClear(); return false; }
        ON_SCOPE_EXIT { Env->DeleteLocalRef(Result); };
        const char* Location=Env->GetStringUTFChars(Result,nullptr);
        if (!Location) { if (Env->ExceptionCheck()) Env->ExceptionClear(); return false; }
        Path=UTF8_TO_TCHAR(Location);
        Env->ReleaseStringUTFChars(Result,Location);
        char Physical[PATH_MAX];
        return Path.StartsWith(TEXT("/")) && ::realpath(TCHAR_TO_UTF8(*Path),Physical) &&
            Path.Equals(UTF8_TO_TCHAR(Physical),ESearchCase::CaseSensitive) &&
            ::lstat(Physical,&Stamp)==0 && S_ISREG(Stamp.st_mode) && Stamp.st_size>0;
    }
    bool Reopen() const
    {
        FWitness Observed;
        return Observed.Capture() && Path.Equals(Observed.Path,ESearchCase::CaseSensitive) && Matches(Observed.Stamp);
    }
};

struct FReadback
{
    uint64 Generation=0;
    FString Digest;
};

FReadback Measure(const FWitness& Source,uint64 Generation,const FThreadSafeBool& Stop)
{
    if (Stop) return {};
    const int File=::open(TCHAR_TO_UTF8(*Source.Path),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if (File<0) return {};
    ON_SCOPE_EXIT { ::close(File); };
    struct stat Stamp{};
    if (::fstat(File,&Stamp)!=0 || !Source.Matches(Stamp)) return {};
    auto Context=IPlatformCrypto::Get().CreateContext();
    if (!Context) return {};
    auto Sha=Context->CreateSHA256Hasher();
    if (Sha.Init()!=EPlatformCryptoResult::Success) return {};
    TArray<uint8> Buffer;
    Buffer.SetNumUninitialized(256*1024);
    int64 Remaining=Stamp.st_size;
    while (Remaining>0)
    {
        if (Stop) return {};
        const auto Count=::read(File,Buffer.GetData(),static_cast<size_t>(FMath::Min<int64>(Remaining,Buffer.Num())));
        if (Count<=0 || Sha.Update(MakeArrayView<const uint8>(Buffer.GetData(),static_cast<int32>(Count)))!=EPlatformCryptoResult::Success)
            return {};
        Remaining-=Count;
    }
    uint8 Digest[32];
    if (Stop || ::read(File,Buffer.GetData(),1)!=0 || ::fstat(File,&Stamp)!=0 || !Source.Matches(Stamp) ||
        !Source.StillCurrent() || Sha.Finalize(MakeArrayView(Digest))!=EPlatformCryptoResult::Success) return {};
    return {Generation,BytesToHex(Digest,UE_ARRAY_COUNT(Digest)).ToLower()};
}

// Only a synchronous game-thread authorization can see this pointer.
// FScope retains its owner through reentrant page refresh or World release.
FOGDeliveryApplicationReview* Scoped=nullptr;
}

struct FOGDeliveryApplicationReview::FState
{
    FOGApplicationLifecycleState Lifecycle;
    FSimpleDelegate OnInterrupted;
    FDelegateHandle Background,Foreground,Deactivate,Reactivate;
    OGDeliveryApplication::FWitness Witness;
    uint64 Generation=1;
    TSharedPtr<FThreadSafeBool,ESPMode::ThreadSafe> Stop;
    TFuture<OGDeliveryApplication::FReadback> Worker;
    TSharedPtr<FOGAndroidDeliveryCopy> Install;
    FString RepairDraft;
    FGuid RepairToken;
    bool bOwnsRepairDraft=false,bRepairInterrupted=false;
    FString Digest;
    bool bFailed=false;
    bool bRequested=false;
};

FOGDeliveryApplicationReview::FOGDeliveryApplicationReview(FSimpleDelegate OnInterrupted)
    :State(MakeUnique<FState>())
{
    State->OnInterrupted=MoveTemp(OnInterrupted);
    State->Background=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddRaw(this,&FOGDeliveryApplicationReview::Background);
    State->Foreground=FCoreDelegates::ApplicationHasEnteredForegroundDelegate.AddRaw(this,&FOGDeliveryApplicationReview::Foreground);
    State->Deactivate=FCoreDelegates::ApplicationWillDeactivateDelegate.AddRaw(this,&FOGDeliveryApplicationReview::Deactivated);
    State->Reactivate=FCoreDelegates::ApplicationHasReactivatedDelegate.AddRaw(this,&FOGDeliveryApplicationReview::Reactivated);
}

FOGDeliveryApplicationReview::~FOGDeliveryApplicationReview()
{
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(State->Background);
    FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Remove(State->Foreground);
    FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(State->Deactivate);
    FCoreDelegates::ApplicationHasReactivatedDelegate.Remove(State->Reactivate);
    Dismiss();
}

void FOGDeliveryApplicationReview::Dismiss()
{
    StopInstall();
    if (State->Stop) *State->Stop=true;
    ++State->Generation;
    State->Stop.Reset();
    State->Worker={};
    State->Digest.Reset();
    State->bFailed=false;
    State->bRequested=false;
}

void FOGDeliveryApplicationReview::Interrupt()
{
    const bool bRequested=State->bRequested;
    if (State->RepairToken.IsValid()) State->bRepairInterrupted=true;
    Dismiss();
    State->bRequested=bRequested;
    State->OnInterrupted.ExecuteIfBound();
}

void FOGDeliveryApplicationReview::Background()
{ if (State->Lifecycle.Enter(EOGApplicationSuspensionReason::Background)) Interrupt(); }
void FOGDeliveryApplicationReview::Foreground()
{ State->Lifecycle.Leave(EOGApplicationSuspensionReason::Background); }
void FOGDeliveryApplicationReview::Deactivated()
{ if (State->Lifecycle.Enter(EOGApplicationSuspensionReason::Deactivated)) Interrupt(); }
void FOGDeliveryApplicationReview::Reactivated()
{ State->Lifecycle.Leave(EOGApplicationSuspensionReason::Deactivated); }

bool FOGDeliveryApplicationReview::Suspended() const { return State->Lifecycle.IsSuspended(); }
bool FOGDeliveryApplicationReview::Ready() const { return !Suspended() && !State->Digest.IsEmpty(); }
bool FOGDeliveryApplicationReview::Failed() const { return State->bFailed; }
void FOGDeliveryApplicationReview::Request() { State->bRequested=true; }
void FOGDeliveryApplicationReview::Retry()
{ if (Failed() && !Suspended()) { Dismiss(); Request(); } }

bool FOGDeliveryApplicationReview::Pump()
{
    check(IsInGameThread());
    if (!State->bRequested || Suspended() || Failed() || Ready()) return false;
    if (State->Worker.IsValid())
    {
        if (!State->Worker.IsReady()) return false;
        auto Result=State->Worker.Get();
        State->Worker={};
        if (State->Stop && !*State->Stop && Result.Generation==State->Generation &&
            Result.Digest.Len()==64 && State->Witness.Reopen())
            State->Digest=MoveTemp(Result.Digest);
        else State->bFailed=true;
        State->Stop.Reset();
        return true;
    }
    if (!State->Witness.Capture()) { State->bFailed=true; return true; }
    State->Stop=MakeShared<FThreadSafeBool,ESPMode::ThreadSafe>(false);
    State->Worker=Async(EAsyncExecution::ThreadPool,
        [Source=State->Witness,Generation=State->Generation,Stop=State->Stop]
        { return OGDeliveryApplication::Measure(Source,Generation,*Stop); });
    return true;
}

FOGDeliveryApplicationReview::FScope::FScope(const TSharedPtr<FOGDeliveryApplicationReview>& Review)
    :Owner(Review),Previous(OGDeliveryApplication::Scoped)
{
    check(IsInGameThread() && Owner.IsValid());
    OGDeliveryApplication::Scoped=Owner.Get();
}
FOGDeliveryApplicationReview::FScope::~FScope()
{ OGDeliveryApplication::Scoped=Previous; }

bool FOGDeliveryApplicationReview::ReadScoped(FString& Digest,bool& bScoped)
{
    auto* Active=IsInGameThread()?OGDeliveryApplication::Scoped:nullptr;
    bScoped=Active!=nullptr;
    if (!Active || !Active->Ready()) return false;
    auto& Current=*Active->State;
    if (!Current.Witness.Reopen())
    {
        Current.Digest.Reset();
        Current.bFailed=true;
        return false;
    }
    Digest=Current.Digest;
    return true;
}

bool FOGDeliveryApplicationReview::PreparingInstall() const { return State->Install.IsValid(); }
bool FOGDeliveryApplicationReview::InstallReadbackReady() const
{ return State->Install && State->Install->Ready(); }
void FOGDeliveryApplicationReview::StopInstall()
{
    if (State->Install) State->Install->Cancel();
    State->Install.Reset();
    State->RepairToken.Invalidate();
}

bool FOGDeliveryApplicationReview::SelectRepairDraft(const FOGContentId& Id,const FOGPlayerRetainedRevision& Choice,
    bool bCreate,FString& Path)
{
    check(IsInGameThread());
    Path.Reset();
    if (Suspended() || State->Install || State->bRequested || State->bRepairInterrupted) return false;
    State->RepairDraft.Reset();
    State->bOwnsRepairDraft=false;
    if (!FOGAndroidDeliveryCopy::RepairDraft(Id,Choice,bCreate,Path)) return false;
    State->RepairDraft=Path;
    State->bOwnsRepairDraft=bCreate;
    return true;
}

bool FOGDeliveryApplicationReview::IsRecoveredDraft(const FString& Source) const
{
    return !Source.IsEmpty() && !State->bOwnsRepairDraft &&
        Source.Equals(State->RepairDraft,ESearchCase::CaseSensitive);
}

bool FOGDeliveryApplicationReview::ConsumeRepairInterruption()
{
    if (Suspended() || !State->bRepairInterrupted) return false;
    State->bRepairInterrupted=false;
    return true;
}

bool FOGDeliveryApplicationReview::AdvanceRepair(UOGGameCoreSubsystem& Core,const FOGContentId& Id,
    const FOGPlayerRetainedRevision& Choice,const FString& Source,FGuid Token,
    bool& bPending,bool& bReleased,FString& Error)
{
    check(IsInGameThread());
    bPending=bReleased=false;
    if (Suspended() || State->bRequested || State->bRepairInterrupted || !Token.IsValid() ||
        Source.IsEmpty() || !Source.Equals(State->RepairDraft,ESearchCase::CaseSensitive))
    { Error=TEXT("Review the selected archive again before repair."); return false; }
    if (!State->Install)
    {
        State->Install=FOGAndroidDeliveryCopy::StartRepair(Core,Id,Choice,Source,Error);
        bPending=State->Install.IsValid();
        if (bPending) State->RepairToken=Token;
        return bPending;
    }
    if (State->RepairToken!=Token || !State->Install->IsRetainedRepair())
    { StopInstall(); Error=TEXT("The retained repair request changed."); return false; }
    if (!State->Install->Ready()) { bPending=true; return true; }
    const auto Approved=State->Install;
    const bool bCommitted=Approved->CommitRepair(Core,Id,Choice,Source,State->bOwnsRepairDraft,bReleased,Error);
    if (State->Install==Approved)
    {
        State->Install.Reset();
        State->RepairToken.Invalidate();
    }
    return bCommitted;
}

bool FOGDeliveryApplicationReview::AdvanceInstall(UOGGameCoreSubsystem& Core,const FString& Envelope,
    const FString& Source,FString& Uri,bool& bPending,FString& Error)
{
    check(IsInGameThread());
    bPending=false;
    Uri.Reset();
    FString Digest;
    bool bScoped=false;
    if (!ReadScoped(Digest,bScoped))
    { Error=TEXT("Recheck this installation before installing content."); return false; }
    auto& Work=OGDeliveryApplication::Scoped->State->Install;
    if (!Work)
    {
        Work=FOGAndroidDeliveryCopy::Start(Envelope,Source,Error);
        bPending=Work.IsValid();
        return bPending;
    }
    if (!Work->Ready()) { bPending=true; return true; }
    // Keep the worker result alive through callbacks and reentrant World
    // release; never let a newly reviewed delivery consume its predecessor.
    const auto Approved=Work;
    const bool bCommitted=Approved->Commit(Core,Envelope,Source,Uri,Error);
    if (Work==Approved) Work.Reset();
    return bCommitted;
}
#endif
