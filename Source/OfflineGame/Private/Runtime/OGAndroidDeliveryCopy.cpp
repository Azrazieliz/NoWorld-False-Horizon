#include "Runtime/OGAndroidDeliveryCopy.h"

#if PLATFORM_ANDROID
#include "Runtime/OGAndroidBackupDocumentBridge.h"
#include "Runtime/OGAndroidPackageAccess.h"
#include "Runtime/OGAndroidStorageMove.h"
#include "Runtime/OGAuthenticatedPackageDelivery.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGManagedCopySpace.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"
#include "Runtime/OGPackageDependencyOrder.h"
#include "Runtime/OGPackageManagerService.h"
#include "Runtime/OGPhoneWorkPressure.h"
#include "Runtime/OGPlayerRetainedContentRevision.h"
#include "Runtime/OGSignedDeliverySet.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGWorldRegionManifest.h"
#include "Async/Async.h"
#include "HAL/FileManager.h"
#include "HAL/ThreadSafeBool.h"
#include "IPlatformCrypto.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Misc/ScopeExit.h"
#include "Misc/ScopeLock.h"
#include "PlatformCryptoTypes.h"
#include "Serialization/Archive.h"

#include <cerrno>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

namespace OGAndroidDelivery
{
// Owned by the synchronous provider call only. This is not a registry of
// verified files. No worker or later delivery can see a former approval.
FOGAndroidDeliveryCopy* Committing=nullptr;
FOGAndroidStorageMove* Moving=nullptr;
FOGAndroidPackageAccess* Accessing=nullptr;
FCriticalSection ClaimLock;
TSet<FString> InFlight;

bool Same(const FString& A,const FString& B)
{ return A.Equals(B,ESearchCase::CaseSensitive); }

bool Key(const FString& Envelope,FString& Out)
{
    FTCHARToUTF8 Bytes(*Envelope);
    auto Context=IPlatformCrypto::Get().CreateContext();
    if (!Context || Bytes.Length()<=0) return false;
    auto Hasher=Context->CreateSHA256Hasher();
    uint8 Digest[32];
    if (Hasher.Init()!=EPlatformCryptoResult::Success ||
        Hasher.Update(MakeArrayView<const uint8>(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length()))!=EPlatformCryptoResult::Success ||
        Hasher.Finalize(MakeArrayView(Digest))!=EPlatformCryptoResult::Success) return false;
    Out=BytesToHex(Digest,UE_ARRAY_COUNT(Digest)).ToLower();
    return true;
}

bool Slot(const FString& Name,bool bAllowUpper=false)
{
    FGuid Parsed;
    return Name.Len()==32 && FGuid::ParseExact(Name,EGuidFormats::Digits,Parsed) && Parsed.IsValid() &&
        Name.Equals(Parsed.ToString(EGuidFormats::Digits).ToLower(),bAllowUpper?ESearchCase::IgnoreCase:ESearchCase::CaseSensitive);
}

struct FDirectory
{
    FString Logical,Physical;

    // Root is an Unreal application directory. Subfolders come solely
    // from generated staging slots, an envelope digest and our own paths.
    bool Bind(const FString& Root,const FString& Relative,bool bCreate)
    {
        if (Root.IsEmpty() || Relative.IsEmpty() || FPaths::IsRelative(Root)) return false;
        auto& Files=IFileManager::Get();
        Logical=FPaths::Combine(Root,Relative);
        if (bCreate && !Files.DirectoryExists(*Root)) Files.MakeDirectory(*Root,true);
        const FString Base=Files.ConvertToAbsolutePathForExternalAppForWrite(*Root);
        const FString Mapped=Files.ConvertToAbsolutePathForExternalAppForWrite(*Logical);
        char Native[PATH_MAX];
        if (Base.IsEmpty() || Mapped.IsEmpty() || !::realpath(TCHAR_TO_UTF8(*Base),Native)) return false;
        const FString Actual=Same(Mapped,FPaths::Combine(Base,Relative))?Relative:Relative.ToLower();
        if (!Same(Mapped,FPaths::Combine(Base,Actual))) return false;
        Physical=UTF8_TO_TCHAR(Native);
        TArray<FString> Parts;
        Actual.ParseIntoArray(Parts,TEXT("/"),true);
        if (Parts.IsEmpty()) return false;
        for (const FString& Part:Parts)
        {
            if (Part==TEXT(".") || Part==TEXT("..") || Part.Contains(TEXT("\\"))) return false;
            Physical=FPaths::Combine(Physical,Part);
            struct stat Stamp{};
            if (::lstat(TCHAR_TO_UTF8(*Physical),&Stamp)!=0)
            {
                if (!bCreate || errno!=ENOENT ||
                    (::mkdir(TCHAR_TO_UTF8(*Physical),0700)!=0 && errno!=EEXIST) ||
                    ::lstat(TCHAR_TO_UTF8(*Physical),&Stamp)!=0) return false;
            }
            if (!S_ISDIR(Stamp.st_mode)) return false;
        }
        return true;
    }

    bool Stage(const FString& Source)
    {
        if (FPaths::GetCleanFilename(Source)!=TEXT("content.pak")) return false;
        FString Folder=FPaths::GetPath(Source),Member;
        const FString End=FPaths::GetCleanFilename(Folder);
        if (FOGSignedDeliverySet::IsOrdinal(End))
        { Member=End; Folder=FPaths::GetPath(Folder); }
        const FString Id=FPaths::GetCleanFilename(Folder);
        if (!Slot(Id,true)) return false;
        FString Relative=FPaths::Combine(TEXT("OfflineGame"),TEXT("DeliveryStaging"),Id);
        if (!Member.IsEmpty()) Relative=FPaths::Combine(Relative,Member);
        return Bind(FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()),Relative,false) &&
            Same(Source,FPaths::Combine(Logical,TEXT("content.pak")));
    }

    bool Child(const FDirectory& Parent,const FString& Id,bool bCreate)
    {
        if (!Slot(Id)) return false;
        char Resolved[PATH_MAX];
        if (!::realpath(TCHAR_TO_UTF8(*Parent.Physical),Resolved) ||
            !Same(Parent.Physical,UTF8_TO_TCHAR(Resolved))) return false;
        const int ParentFd=::open(Resolved,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
        if (ParentFd<0) return false;
        ON_SCOPE_EXIT { ::close(ParentFd); };
        Logical=FPaths::Combine(Parent.Logical,Id);
        Physical=FPaths::Combine(Parent.Physical,Id);
        if (bCreate && ::mkdirat(ParentFd,TCHAR_TO_UTF8(*Id),0700)!=0) return false;
        struct stat Stamp{},Observed{};
        return ::fstatat(ParentFd,TCHAR_TO_UTF8(*Id),&Stamp,AT_SYMLINK_NOFOLLOW)==0 && S_ISDIR(Stamp.st_mode) &&
            ::lstat(TCHAR_TO_UTF8(*Physical),&Observed)==0 && Stamp.st_dev==Observed.st_dev && Stamp.st_ino==Observed.st_ino;
    }
};

struct FFile
{
    FString Logical,Physical;
    struct stat Stamp{};

    void Bind(const FDirectory& Parent)
    {
        Logical=FPaths::Combine(Parent.Logical,TEXT("content.pak"));
        Physical=FPaths::Combine(Parent.Physical,TEXT("content.pak"));
    }
    bool SameObject(const struct stat& Other) const
    {
        return S_ISREG(Other.st_mode) && Other.st_nlink==1 && Other.st_dev==Stamp.st_dev &&
            Other.st_ino==Stamp.st_ino && Other.st_uid==Stamp.st_uid;
    }
    bool Matches(const struct stat& Observed) const
    {
        return SameObject(Observed) && Observed.st_size==Stamp.st_size &&
            Observed.st_mtim.tv_sec==Stamp.st_mtim.tv_sec && Observed.st_mtim.tv_nsec==Stamp.st_mtim.tv_nsec &&
            Observed.st_ctim.tv_sec==Stamp.st_ctim.tv_sec && Observed.st_ctim.tv_nsec==Stamp.st_ctim.tv_nsec;
    }
    bool Current() const
    {
        if (Logical.IsEmpty() || Physical.IsEmpty()) return false;
        const FString ReadName=IFileManager::Get().ConvertToAbsolutePathForExternalAppForRead(*Logical);
        char Real[PATH_MAX];
        struct stat Observed{};
        return !ReadName.IsEmpty() && ::realpath(TCHAR_TO_UTF8(*ReadName),Real) &&
            Same(Physical,UTF8_TO_TCHAR(Real)) && ::lstat(Real,&Observed)==0 && Matches(Observed);
    }
    bool Capture()
    {
        return ::lstat(TCHAR_TO_UTF8(*Physical),&Stamp)==0 && Stamp.st_size>0 && Current();
    }
    bool Verify(const FString& Expected,const FThreadSafeBool& Stop) const
    {
        FString Digest,Failure;
        return !Stop && Current() &&
            FOGLocallyInstalledPackageProvider::HashFileSha256Cancellable(Logical,Digest,Failure,[&]{return bool(Stop);}) &&
            Same(Expected,Digest) && !Stop && Current();
    }
};

bool RepairKey(const FOGContentId& Id,const FOGPlayerRetainedRevision& Choice,FString& Out)
{
    if (!Id.IsValid() || Choice.Version<=0 || Choice.ContentHash.Len()!=71 ||
        !Choice.ContentHash.StartsWith(TEXT("sha256:"),ESearchCase::CaseSensitive)) return false;
    for (int32 I=7;I<Choice.ContentHash.Len();++I)
        if (!FChar::IsHexDigit(Choice.ContentHash[I])) return false;
    // A locator only. Neither staging nor the signed-install path takes
    // package authority from this key or the corresponding directory.
    return Key(TEXT("noworld.repair-draft/1|")+Id.ToString()+TEXT("|")+
        FString::FromInt(Choice.Version)+TEXT("|")+Choice.ContentHash.ToLower(),Out);
}

bool RepairParent(const FString& KeyString,bool bCreate,FDirectory& Parent)
{
    return Parent.Bind(FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()),
        FPaths::Combine(TEXT("OfflineGame"),TEXT("PackageIntake"),TEXT("repair-")+KeyString),bCreate);
}

bool SameDecision(const FOGTrustedOptionalPackageInstall& A,const FOGTrustedOptionalPackageInstall& B,
    bool bRetainedRepair)
{
    const bool bSignedDelivery=!bRetainedRepair;
    return A.bAuthenticatedDelivery==bSignedDelivery && B.bAuthenticatedDelivery==bSignedDelivery &&
        A.PackageId==B.PackageId &&
        A.Version==B.Version && A.MountOrder==B.MountOrder && Same(A.Sha256,B.Sha256) &&
        Same(A.ManifestJson,B.ManifestJson) && A.PreviousVersion==B.PreviousVersion &&
        Same(A.PreviousSha256,B.PreviousSha256) && Same(A.PreviousManifestSha256,B.PreviousManifestSha256);
}
}

// Shared bytes only. No signed or retained grant crosses into a storage
// move, and an installation can never see a relocation's active witness.
namespace OGAndroidDelivery
{
struct FManagedTransfer
{
    FString EnvelopeKey,Failure;
    FFile Source,Candidate;
    FThreadSafeBool Stop=false;
    bool bClaimed=false,bOwnsCandidate=false,bKeepCandidate=false;

    ~FManagedTransfer()
    {
        // Only a new file opened exclusively by this operation can be
        // removed. Recovered files and any possible receipt target survive.
        if (bOwnsCandidate && !bKeepCandidate && Candidate.Current() &&
            ::unlink(TCHAR_TO_UTF8(*Candidate.Physical))==0)
            ::rmdir(TCHAR_TO_UTF8(*FPaths::GetPath(Candidate.Physical))); // Empty only.
        if (bClaimed)
        {
            FScopeLock Scope(&OGAndroidDelivery::ClaimLock);
            OGAndroidDelivery::InFlight.Remove(EnvelopeKey);
        }
    }

    bool Claim(FString& Error)
    {
        FScopeLock Scope(&ClaimLock);
        if (EnvelopeKey.IsEmpty() || bClaimed || InFlight.Contains(EnvelopeKey))
        { Error=TEXT("A previous copy is still closing. Try again after it stops."); return false; }
        InFlight.Add(EnvelopeKey);
        bClaimed=true;
        return true;
    }

    bool CopyFresh(const OGAndroidDelivery::FDirectory& Parent)
    {
        FOGManagedCopySpace Space;
        if (!Space.Reserve(Parent.Physical,static_cast<uint64>(Source.Stamp.st_size)))
        { Failure=TEXT("There is not enough working space for this content installation."); return false; }
        if (Stop || !Source.Current()) return false;
        TUniquePtr<FArchive> Input(IFileManager::Get().CreateFileReader(*Source.Logical));
        if (!Input || Input->TotalSize()!=Source.Stamp.st_size) return false;
        OGAndroidDelivery::FDirectory Fresh;
        if (!Fresh.Child(Parent,FGuid::NewGuid().ToString(EGuidFormats::Digits).ToLower(),true)) return false;
        Candidate.Bind(Fresh);
        const int Directory=::open(TCHAR_TO_UTF8(*Fresh.Physical),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
        if (Directory<0) return false;
        ON_SCOPE_EXIT { ::close(Directory); };
        const int Output=::openat(Directory,"content.pak",O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC|O_NOFOLLOW,0600);
        if (Output<0) return false;
        bool bOpen=true;
        ON_SCOPE_EXIT
        {
            if (bOpen)
            {
                struct stat Closing{};
                if (bOwnsCandidate && ::fstat(Output,&Closing)==0 && Candidate.SameObject(Closing))
                    Candidate.Stamp=Closing;
                ::close(Output);
            }
        };
        if (::fstat(Output,&Candidate.Stamp)!=0 || !Candidate.SameObject(Candidate.Stamp)) return false;
        bOwnsCandidate=true;
        TArray<uint8> Buffer;
        Buffer.SetNumUninitialized(256*1024);
        int64 Remaining=Source.Stamp.st_size;
        while (Remaining>0)
        {
            if (Stop) return false;
            const int32 Count=static_cast<int32>(FMath::Min<int64>(Remaining,Buffer.Num()));
            Input->Serialize(Buffer.GetData(),Count);
            if (Input->IsError()) return false;
            int32 Cursor=0;
            while (Cursor<Count)
            {
                if (Stop) return false;
                const auto Written=::write(Output,Buffer.GetData()+Cursor,static_cast<size_t>(Count-Cursor));
                if (Written<=0) return false;
                Cursor+=static_cast<int32>(Written);
            }
            Remaining-=Count;
        }
        struct stat Final{};
        if (!Input->Close() || Input->IsError() || Stop || ::fsync(Output)!=0 ||
            ::fstat(Output,&Final)!=0 || !Candidate.SameObject(Final) || Final.st_size!=Source.Stamp.st_size) return false;
        Candidate.Stamp=Final;
        bOpen=false;
        if (::close(Output)!=0 || !Source.Current() || !Candidate.Current()) return false;
        // Android storage layers do not all support directory fsync. An I/O
        // failure on one that does must not be reported as a durable copy.
        if (::fsync(Directory)!=0 && errno!=EINVAL && errno!=ENOTSUP) return false;
        return !Stop && Source.Current() && Candidate.Current();
    }
};
}

struct FOGAndroidDeliveryCopy::FData : OGAndroidDelivery::FManagedTransfer
{
    FString Root;
    FOGTrustedOptionalPackageInstall Expected;
    bool bRetainedRepair=false;
    bool bSourceVerified=false,bCandidateVerified=false;

    bool Prepare()
    {
        if (!Source.Verify(Expected.Sha256.ToLower(),Stop))
        { Failure=TEXT("The staged content differs from its authorized revision."); return false; }
        bSourceVerified=true;
        // A verified, previously committed revision may need no copy at all.
        // Leave that decision to canonical reconciliation even on disk-full.
        OGAndroidDelivery::FDirectory Parent;
        const FString Relative=FPaths::Combine(TEXT("OfflineGameOptionalPackages"),TEXT("Artifacts"),
            TEXT("review-")+EnvelopeKey);
        const FString Persistent=FPaths::ConvertRelativePathToFull(FPaths::ProjectPersistentDownloadDir());
        if (!Parent.Bind(Persistent,Relative,true) ||
            !OGAndroidDelivery::Same(Parent.Logical,FPaths::Combine(Root,TEXT("Artifacts"),TEXT("review-")+EnvelopeKey)))
        { Failure=TEXT("Cannot establish a safe managed installation directory."); return !Stop; }
        // A previous process may have completed the copy before publishing
        // a receipt. A directory name is not proof: independently reopen
        // and rehash every candidate, never mutate an earlier file.
        TArray<FString> Slots;
        IFileManager::Get().FindFiles(Slots,*FPaths::Combine(Parent.Logical,TEXT("*")),false,true);
        Slots.Sort();
        for (const auto& Name:Slots)
        {
            if (Stop) return false;
            OGAndroidDelivery::FDirectory Existing;
            if (!Existing.Child(Parent,Name,false)) continue;
            OGAndroidDelivery::FFile Retained;
            Retained.Bind(Existing);
            if (!Retained.Capture() || Retained.Stamp.st_size!=Source.Stamp.st_size ||
                !Retained.Verify(Expected.Sha256.ToLower(),Stop)) continue;
            Candidate=MoveTemp(Retained);
            bCandidateVerified=true;
            return !Stop && Source.Current();
        }
        bCandidateVerified=CopyFresh(Parent) && Candidate.Verify(Expected.Sha256.ToLower(),Stop);
        if (!bCandidateVerified && Failure.IsEmpty()) Failure=TEXT("The managed installation copy could not be verified.");
        return !Stop && Source.Current();
    }
};

TSharedPtr<FOGAndroidDeliveryCopy> FOGAndroidDeliveryCopy::Start(const FString& Envelope,const FString& Source,FString& Error)
{
    check(IsInGameThread());
    auto Work=MakeShared<FOGAndroidDeliveryCopy>();
    Work->Data=MakeShared<FData,ESPMode::ThreadSafe>();
    const auto Task=Work->Data;
    OGAndroidDelivery::FDirectory Stage;
    if (!FOGAuthenticatedPackageDelivery::VerifyForInstalledApplication(Envelope,Task->Expected,Error) ||
        !Task->Expected.bAuthenticatedDelivery || !OGAndroidDelivery::Key(Envelope,Task->EnvelopeKey) ||
        !Stage.Stage(Source))
    { if (Error.IsEmpty()) Error=TEXT("The delivery is not in the active app-owned staging area."); return nullptr; }
    Task->Source.Bind(Stage);
    if (!Work->Launch(Error)) return nullptr;
    return Work;
}

bool FOGAndroidDeliveryCopy::RepairDraft(const FOGContentId& Id,const FOGPlayerRetainedRevision& Choice,
    bool bCreate,FString& Path)
{
    check(IsInGameThread());
    Path.Reset();
    FString Key;
    OGAndroidDelivery::FDirectory Parent;
    if (!OGAndroidDelivery::RepairKey(Id,Choice,Key) ||
        !OGAndroidDelivery::RepairParent(Key,bCreate,Parent)) return false;
    if (bCreate)
    {
        OGAndroidDelivery::FDirectory Slot;
        if (!Slot.Child(Parent,FGuid::NewGuid().ToString(EGuidFormats::Digits).ToLower(),true)) return false;
        Path=FPaths::Combine(Slot.Logical,TEXT("content.pak"));
        return true;
    }

    // Enumerate only this revision's generated slots. Previous loose files,
    // incomplete .pending streams and unknown names are not candidates.
    const int Directory=::open(TCHAR_TO_UTF8(*Parent.Physical),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if (Directory<0) return false;
    DIR* Entries=::fdopendir(Directory);
    if (!Entries) { ::close(Directory); return false; }
    ON_SCOPE_EXIT { ::closedir(Entries); };
    struct timespec Latest{};
    for (;;)
    {
        errno=0;
        const auto* Entry=::readdir(Entries);
        if (!Entry)
        {
            if (errno) { Path.Reset(); return false; }
            return !Path.IsEmpty();
        }
        OGAndroidDelivery::FDirectory Slot;
        if (!Slot.Child(Parent,UTF8_TO_TCHAR(Entry->d_name),false)) continue;
        OGAndroidDelivery::FFile File;
        File.Bind(Slot);
        if (!File.Capture()) continue;
        const auto& Time=File.Stamp.st_mtim;
        if (Path.IsEmpty() || Time.tv_sec>Latest.tv_sec || (Time.tv_sec==Latest.tv_sec &&
            (Time.tv_nsec>Latest.tv_nsec || (Time.tv_nsec==Latest.tv_nsec && File.Logical<Path))))
        { Latest=Time; Path=File.Logical; }
    }
}

TSharedPtr<FOGAndroidDeliveryCopy> FOGAndroidDeliveryCopy::StartRepair(const UOGGameCoreSubsystem& Core,
    const FOGContentId& Id,const FOGPlayerRetainedRevision& Choice,const FString& Source,FString& Error)
{
    check(IsInGameThread());
    auto Work=MakeShared<FOGAndroidDeliveryCopy>();
    Work->Data=MakeShared<FData,ESPMode::ThreadSafe>();
    const auto Task=Work->Data;
    OGAndroidDelivery::FDirectory Parent,Slot;
    if (!Core.ResolvePlayerRetainedRepair(Id,Choice,Task->Expected,Error) ||
        Task->Expected.bAuthenticatedDelivery || Task->Expected.PackageId!=Id || Task->Expected.Version!=Choice.Version ||
        !Choice.ContentHash.Equals(TEXT("sha256:")+Task->Expected.Sha256,ESearchCase::CaseSensitive) ||
        !OGAndroidDelivery::RepairKey(Id,Choice,Task->EnvelopeKey) ||
        !OGAndroidDelivery::RepairParent(Task->EnvelopeKey,false,Parent) ||
        !Slot.Child(Parent,FPaths::GetCleanFilename(FPaths::GetPath(Source)),false))
    { if (Error.IsEmpty()) Error=TEXT("The retained repair source is no longer available."); return nullptr; }
    Task->bRetainedRepair=true;
    Task->Source.Bind(Slot);
    if (!OGAndroidDelivery::Same(Source,Task->Source.Logical))
    { Error=TEXT("The repair archive is outside this revision's temporary folder."); return nullptr; }
    if (!Work->Launch(Error)) return nullptr;
    return Work;
}

bool FOGAndroidDeliveryCopy::Launch(FString& Error)
{
    const auto Task=Data;
    Task->Root=FOGLocallyInstalledPackageProvider::DefaultRoot();
    if (Task->Root.IsEmpty() || !Task->Source.Capture())
    { Error=TEXT("The selected staged archive is unavailable."); return false; }
    if (!Task->Claim(Error)) return false;
    Worker=Async(EAsyncExecution::ThreadPool,[Task](){ return Task->Prepare(); });
    return true;
}

FOGAndroidDeliveryCopy::~FOGAndroidDeliveryCopy() { Cancel(); }
void FOGAndroidDeliveryCopy::Cancel() { if (Data) Data->Stop=true; }
bool FOGAndroidDeliveryCopy::Ready() const { return Worker.IsValid() && Worker.IsReady(); }

bool FOGAndroidDeliveryCopy::Commit(UOGGameCoreSubsystem& Core,const FString& Envelope,const FString& Source,
    FString& Uri,FString& Error)
{
    check(IsInGameThread());
    FString Key;
    if (!Ready()) { Error=TEXT("The installation copy is still being checked."); return false; }
    if (IsRetainedRepair() || !Worker.Get() || !Data->bSourceVerified || Data->Stop ||
        OGAndroidDelivery::Committing || !OGAndroidDelivery::Key(Envelope,Key) ||
        !OGAndroidDelivery::Same(Key,Data->EnvelopeKey) || !OGAndroidDelivery::Same(Source,Data->Source.Logical) ||
        !Data->Source.Current())
    { Error=Data->Failure.IsEmpty()?TEXT("The reviewed delivery changed or was interrupted."):Data->Failure; return false; }
    TGuardValue<FOGAndroidDeliveryCopy*> Scope(OGAndroidDelivery::Committing,this);
    return Core.InstallAuthenticatedOptionalPackage(Envelope,Source,Uri,Error);
}

bool FOGAndroidDeliveryCopy::IsRetainedRepair() const
{ return Data && Data->bRetainedRepair; }

bool FOGAndroidDeliveryCopy::CommitRepair(UOGGameCoreSubsystem& Core,const FOGContentId& Id,
    const FOGPlayerRetainedRevision& Choice,const FString& Source,bool bOwnsDraft,bool& bReleased,FString& Error)
{
    check(IsInGameThread());
    bReleased=false;
    FString Key;
    if (!Ready() || !IsRetainedRepair() || !Worker.Get() || !Data->bSourceVerified || Data->Stop ||
        OGAndroidDelivery::Committing || !OGAndroidDelivery::RepairKey(Id,Choice,Key) ||
        !OGAndroidDelivery::Same(Key,Data->EnvelopeKey) || !OGAndroidDelivery::Same(Source,Data->Source.Logical) ||
        !Data->Source.Current())
    { Error=Data->Failure.IsEmpty()?TEXT("The repair draft changed or was interrupted."):Data->Failure; return false; }
    {
        TGuardValue<FOGAndroidDeliveryCopy*> Scope(OGAndroidDelivery::Committing,this);
        // The public repair command obtains the native decision again. The
        // provider must match that exact decision, path and source witness.
        if (!Core.RepairPlayerRetainedPackageFile(Id,Choice,Source,Error)) return false;
    }
    // Only retire a fresh draft after this exact independently checked
    // destination was published. A retained reuse, old draft, ambiguous
    // result or changed file keeps all copies. No recursive cleanup.
    if (!Data->Stop && bOwnsDraft && Data->bKeepCandidate && Data->bCandidateVerified &&
        Data->Candidate.Current() && !Data->Candidate.SameObject(Data->Source.Stamp) &&
        Data->Source.Current() && ::unlink(TCHAR_TO_UTF8(*Data->Source.Physical))==0)
    {
        bReleased=true;
        ::rmdir(TCHAR_TO_UTF8(*FPaths::GetPath(Data->Source.Physical)));
    }
    return true;
}

FOGAndroidDeliveryCopy* FOGAndroidDeliveryCopy::Current()
{ return IsInGameThread()?OGAndroidDelivery::Committing:nullptr; }

bool FOGAndroidDeliveryCopy::VerifiedSource(const FOGTrustedOptionalPackageInstall& Expected,const FString& Root,
    const FString& Source,FString& Hash,FString& Error) const
{
    if (Current()!=this || Data->Stop || !Data->bSourceVerified ||
        !OGAndroidDelivery::SameDecision(Expected,Data->Expected,IsRetainedRepair()) || !OGAndroidDelivery::Same(Root,Data->Root) ||
        !OGAndroidDelivery::Same(Source,Data->Source.Logical) || !Data->Source.Current())
    { Error=TEXT("The signed archive or its installation authority changed."); return false; }
    Hash=Data->Expected.Sha256.ToLower();
    return true;
}

bool FOGAndroidDeliveryCopy::VerifiedDestination(FString& Destination,FString& Error) const
{
    if (Current()!=this || Data->Stop || !Data->bCandidateVerified || !Data->Candidate.Current() ||
        Data->Candidate.Stamp.st_size!=Data->Source.Stamp.st_size)
    { Error=Data->Failure.IsEmpty()?TEXT("The prepared installation is unavailable or changed."):Data->Failure; return false; }
    Destination=Data->Candidate.Logical;
    return true;
}

bool FOGAndroidDeliveryCopy::PrepareReceipt(const FOGTrustedOptionalPackageInstall& Expected,const FString& Root,
    const FString& Source,const FString& Destination,FString& Error)
{
    FString Hash,Observed;
    if (!VerifiedSource(Expected,Root,Source,Hash,Error) || !VerifiedDestination(Observed,Error) ||
        !OGAndroidDelivery::Same(Destination,Observed))
    { if (Error.IsEmpty()) Error=TEXT("The managed installation moved before publication."); return false; }
    // Preserve the copy even if publication has an ambiguous result.
    Data->bKeepCandidate=true;
    return true;
}

namespace OGAndroidDelivery
{
bool BindManagedPak(const FString& Path,FFile& File)
{
    if (!Same(FPaths::GetCleanFilename(Path),TEXT("content.pak"))) return false;
    const FString Folder=FPaths::GetPath(Path);
    for (const FString& Directory:{FPaths::ProjectSavedDir(),FPaths::ProjectPersistentDownloadDir()})
    {
        FString Base=FPaths::ConvertRelativePathToFull(Directory);
        FPaths::NormalizeDirectoryName(Base);
        if (Base.IsEmpty() || !Folder.StartsWith(Base+TEXT("/"),ESearchCase::CaseSensitive)) continue;
        const FString Relative=Folder.Mid(Base.Len()+1);
        if (!Relative.StartsWith(TEXT("OfflineGameOptionalPackages/Artifacts/"),ESearchCase::CaseSensitive) &&
            !Relative.StartsWith(TEXT("OfflineGame/Packages/Artifacts/"),ESearchCase::CaseSensitive)) continue;
        FDirectory Parent;
        if (!Parent.Bind(Base,Relative,false)) return false;
        File.Bind(Parent);
        return Same(File.Logical,Path) && File.Capture();
    }
    return false;
}

struct FRelocation : FManagedTransfer
{
    FString ExpectedHash,Base,Relative;
    bool bReusingTransition=false;

    bool PairCurrent() const
    {
        return !Stop && !Candidate.SameObject(Source.Stamp) &&
            Candidate.Stamp.st_size==Source.Stamp.st_size && Source.Current() && Candidate.Current();
    }

    bool VerifyPair() const
    {
        // Preserve the storage service's byte-for-byte comparison, not just
        // a digest comparison. Bind the readbacks to open OS file identities
        // and the exact native receipt hash, both before and after the read.
        if (!PairCurrent()) return false;
        const int A=::open(TCHAR_TO_UTF8(*Source.Physical),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
        if (A<0) return false;
        ON_SCOPE_EXIT { ::close(A); };
        const int B=::open(TCHAR_TO_UTF8(*Candidate.Physical),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
        if (B<0) return false;
        ON_SCOPE_EXIT { ::close(B); };
        const auto Bound=[&]()
        {
            struct stat Left{},Right{};
            return ::fstat(A,&Left)==0 && ::fstat(B,&Right)==0 && Source.Matches(Left) && Candidate.Matches(Right);
        };
        if (!Bound()) return false;
        auto Context=IPlatformCrypto::Get().CreateContext();
        if (!Context) return false;
        auto Sha=Context->CreateSHA256Hasher();
        if (Sha.Init()!=EPlatformCryptoResult::Success) return false;
        TArray<uint8> Left,Right;
        Left.SetNumUninitialized(128*1024);
        Right.SetNumUninitialized(Left.Num());
        const auto Read=[&](int File,uint8* Bytes,int32 Count)
        {
            int32 Total=0;
            while (Total<Count)
            {
                if (Stop) return false;
                const auto Taken=::read(File,Bytes+Total,static_cast<size_t>(Count-Total));
                if (Taken<0 && errno==EINTR) continue;
                if (Taken<=0) return false;
                Total+=static_cast<int32>(Taken);
            }
            return true;
        };
        int64 Remaining=Source.Stamp.st_size;
        while (Remaining>0)
        {
            const int32 Count=static_cast<int32>(FMath::Min<int64>(Remaining,Left.Num()));
            if (!Read(A,Left.GetData(),Count) || !Read(B,Right.GetData(),Count) ||
                FMemory::Memcmp(Left.GetData(),Right.GetData(),Count)!=0 ||
                Sha.Update(MakeArrayView<const uint8>(Left.GetData(),Count))!=EPlatformCryptoResult::Success) return false;
            Remaining-=Count;
        }
        uint8 Digest[32];
        return !Stop && ::read(A,Left.GetData(),1)==0 && ::read(B,Right.GetData(),1)==0 && Bound() &&
            Sha.Finalize(MakeArrayView(Digest))==EPlatformCryptoResult::Success &&
            Same(ExpectedHash,BytesToHex(Digest,UE_ARRAY_COUNT(Digest)).ToLower()) && PairCurrent();
    }

    bool Prepare()
    {
        if (!Source.Verify(ExpectedHash,Stop))
        { Failure=TEXT("The retained source could not be verified."); return false; }
        if (!bReusingTransition)
        {
            FDirectory Parent;
            if (Stop || !Parent.Bind(Base,Relative,true) || !CopyFresh(Parent)) return false;
        }
        return VerifyPair();
    }
};
}

struct FOGAndroidStorageMove::FState
{
    TWeakObjectPtr<UOGGameCoreSubsystem> Owner;
    IOGWorldStore* Store=nullptr;
    FOGOptionalPackageHost* Host=nullptr;
    FOGContentPackageRecord Reviewed,Selected;
    FOGOptionalPackageStorageReceiptMove Receipt;
    FString OriginalJson,ApprovedRoot;
    FName StorageClass;
    TSharedPtr<OGAndroidDelivery::FRelocation,ESPMode::ThreadSafe> Bytes;
    TFuture<bool> Worker;
    FDelegateHandle Background,Deactivate;
    EPhase Phase=EPhase::Copying;
    bool bBytesReady=false,bMayHavePublished=false,bCommitted=false;
};

FOGAndroidStorageMove::FOGAndroidStorageMove() : State(MakeUnique<FState>())
{
    State->Bytes=MakeShared<OGAndroidDelivery::FRelocation,ESPMode::ThreadSafe>();
    State->Background=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddRaw(this,&FOGAndroidStorageMove::Cancel);
    State->Deactivate=FCoreDelegates::ApplicationWillDeactivateDelegate.AddRaw(this,&FOGAndroidStorageMove::Cancel);
}

FOGAndroidStorageMove::~FOGAndroidStorageMove()
{
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(State->Background);
    FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(State->Deactivate);
    Cancel();
}

FOGAndroidStorageMove::EPhase FOGAndroidStorageMove::Phase() const { return State->Phase; }

void FOGAndroidStorageMove::Cancel()
{
    State->Bytes->Stop=true;
    if (Phase()==EPhase::Retiring || Phase()==EPhase::Copying)
        State->Phase=State->bCommitted?EPhase::Deferred:
            State->bMayHavePublished?EPhase::Unconfirmed:EPhase::Cancelled;
}

FOGAndroidStorageMove* FOGAndroidStorageMove::Current()
{ return IsInGameThread()?OGAndroidDelivery::Moving:nullptr; }

TSharedPtr<FOGAndroidStorageMove> FOGAndroidStorageMove::Start(UOGGameCoreSubsystem& Core,
    const FOGContentPackageRecord& Reviewed,FString& Error)
{
    check(IsInGameThread());
    Error.Reset();
    if (Current() || !Core.IsCoreReady() || !Core.GetWorldStore() || !Core.GetOptionalPackageHost() ||
        !Reviewed.PackageId.IsValid() || Reviewed.bActivated || !Reviewed.bInstalled || !Reviewed.bValidated ||
        Reviewed.DownloadState!=TEXT("installed") || Reviewed.Version<1)
    { Error=TEXT("Choose an inactive, installed revision for storage management."); return {}; }
    TSharedPtr<FOGAndroidStorageMove> Review=MakeShareable(new FOGAndroidStorageMove());
    auto& S=*Review->State;
    auto& Transfer=*S.Bytes;
    S.Owner=&Core;
    S.Store=Core.GetWorldStore();
    S.Host=Core.GetOptionalPackageHost();
    S.Reviewed=Reviewed;
    FString Other,OtherRoot;
    if (!Review->MatchLive(Core,Error) ||
        !ReadAuthority(*S.Store,S.Reviewed,S.OriginalJson,Other,OtherRoot,Error) ||
        !OGAndroidDelivery::BindManagedPak(Reviewed.InstallUri,Transfer.Source))
    { if (Error.IsEmpty()) Error=TEXT("The native storage source could not be verified."); return {}; }
    Transfer.ExpectedHash=Reviewed.ContentHash.Mid(7).ToLower();
    const bool bExternal=Reviewed.StorageClass!=FName(TEXT("managed_external"));
    S.StorageClass=bExternal?TEXT("managed_external"):TEXT("local_hot");
    Transfer.Base=FPaths::ConvertRelativePathToFull(bExternal?FPaths::ProjectPersistentDownloadDir():FPaths::ProjectSavedDir());
    FPaths::NormalizeDirectoryName(Transfer.Base);
    S.ApprovedRoot=FPaths::Combine(Transfer.Base,TEXT("OfflineGame"),TEXT("Packages"));
    const FString Key=Reviewed.PackageId.ToString()+TEXT("|")+FString::FromInt(Reviewed.Version)+TEXT("|")+Reviewed.ContentHash;
    Transfer.Relative=FPaths::Combine(TEXT("OfflineGame"),TEXT("Packages"),TEXT("Artifacts"),FMD5::HashAnsiString(*Key));
    const FString Parent=FPaths::Combine(Transfer.Base,Transfer.Relative);
    if (!Other.IsEmpty() && (OGAndroidDelivery::Same(OtherRoot,Parent) ||
        (OGAndroidDelivery::Same(FPaths::GetPath(OtherRoot),Parent) &&
         OGAndroidDelivery::Slot(FPaths::GetCleanFilename(OtherRoot)))) &&
        OGAndroidDelivery::Same(Other,FPaths::Combine(OtherRoot,TEXT("content.pak"))) &&
        IFileManager::Get().FileExists(*Other))
    {
        if (!FOGLocallyInstalledPackageProvider::IsInterruptedMoveTarget(Reviewed,Other,OtherRoot) ||
            !OGAndroidDelivery::BindManagedPak(Other,Transfer.Candidate))
        { Error=TEXT("The interrupted storage selection needs review. Both copies were kept."); return {}; }
        Transfer.bReusingTransition=true;
    }
    if (!OGAndroidDelivery::Key(TEXT("noworld.storage/1|")+Key,Transfer.EnvelopeKey) || !Transfer.Claim(Error))
    { if (Error.IsEmpty()) Error=TEXT("This storage operation is unavailable."); return {}; }
    return Review;
}

bool FOGAndroidStorageMove::MatchLive(UOGGameCoreSubsystem& Core,FString& Error) const
{
    const auto& S=*State;
    const auto& Expected=S.bCommitted?S.Selected:S.Reviewed;
    bool bFound=false;
    FOGContentPackageRecord Record;
    if (S.Bytes->Stop || S.Owner.Get()!=&Core || !Core.IsCoreReady() || Core.GetWorldStore()!=S.Store ||
        Core.GetOptionalPackageHost()!=S.Host || !S.Store->IsOpen() || S.Store->IsWriteTransactionActive() ||
        !S.Store->TryReadContentPackageRecord(Expected.PackageId,bFound,Record,Error) || !bFound ||
        !Matches(Expected,Record) || !FOGWorldRegionManifest::IsPlayerVisible(Record,*S.Store,S.Host,Core.GetCanonicalWorldTick()))
    { if (Error.IsEmpty()) Error=TEXT("This content or its World changed during the storage review."); return false; }
    return true;
}

bool FOGAndroidStorageMove::FilesCurrent() const
{
    return Current()==this && State->bBytesReady &&
        (Phase()==EPhase::Copying || Phase()==EPhase::Retiring) && State->Bytes->PairCurrent();
}

bool FOGAndroidStorageMove::ReadDigest(const FOGContentPackageRecord& Record,const FString& Filename,
    FString& Hash,FString& Error) const
{
    const auto& Transfer=*State->Bytes;
    if (!FilesCurrent() || !Matches(Record,State->bCommitted?State->Selected:State->Reviewed) ||
        (!OGAndroidDelivery::Same(Filename,Transfer.Source.Logical) &&
         !OGAndroidDelivery::Same(Filename,Transfer.Candidate.Logical)))
    { Error=TEXT("This file is not the measured storage selection."); return false; }
    Hash=Transfer.ExpectedHash;
    return true;
}

bool FOGAndroidStorageMove::SelectRoot(const FOGContentPackageRecord& Record,FName StorageClass,
    FString& ArtifactRoot,FString& Error) const
{
    const auto& Transfer=*State->Bytes;
    const FString Slot=FPaths::GetPath(Transfer.Candidate.Logical);
    if (!FilesCurrent() || State->bCommitted || Phase()!=EPhase::Copying ||
        !Matches(Record,State->Reviewed) || StorageClass!=State->StorageClass ||
        !OGAndroidDelivery::Same(ArtifactRoot,FPaths::Combine(Transfer.Base,Transfer.Relative)) ||
        (!(Transfer.bReusingTransition && OGAndroidDelivery::Same(Slot,ArtifactRoot)) &&
         !(OGAndroidDelivery::Same(FPaths::GetPath(Slot),ArtifactRoot) &&
           OGAndroidDelivery::Slot(FPaths::GetCleanFilename(Slot)))))
    { Error=TEXT("The managed storage destination changed."); return false; }
    ArtifactRoot=Slot;
    return true;
}

bool FOGAndroidStorageMove::MatchCopy(const FOGContentPackageRecord& Record,const FString& Destination,
    FName StorageClass,bool bReusingTransition,FString& Error) const
{
    const auto& Transfer=*State->Bytes;
    if (!FilesCurrent() || State->bCommitted || Phase()!=EPhase::Copying ||
        !Matches(Record,State->Reviewed) || StorageClass!=State->StorageClass ||
        !OGAndroidDelivery::Same(Transfer.Candidate.Logical,Destination) ||
        Transfer.bReusingTransition!=bReusingTransition || (!bReusingTransition && !Transfer.bOwnsCandidate))
    { Error=TEXT("Move authorization no longer covers the selected copy."); return false; }
    return true;
}

bool FOGAndroidStorageMove::BeforePublish(const FOGOptionalPackageStorageReceiptMove& Receipt,FString& Error)
{
    if (!FilesCurrent() || State->bMayHavePublished || State->bCommitted || Phase()!=EPhase::Copying ||
        !OGAndroidDelivery::Same(Receipt.OriginalJson,State->OriginalJson) || Receipt.ReceiptFilename.IsEmpty() ||
        Receipt.DestinationJson.IsEmpty() || Receipt.TransitionJson.IsEmpty())
    { Error=TEXT("The authorized installation changed before publication."); return false; }
    State->Receipt=Receipt;
    State->bMayHavePublished=true;
    // Publication failure may be ambiguous. This is no longer scratch.
    State->Bytes->bKeepCandidate=true;
    return true;
}

void FOGAndroidStorageMove::Committed(const FOGContentPackageRecord& Selected)
{
    State->Selected=Selected;
    State->bCommitted=true;
    if (State->Bytes->Stop) State->Phase=EPhase::Deferred;
}

FOGAndroidStorageMove::EPhase FOGAndroidStorageMove::Pump(UOGGameCoreSubsystem& Core,FString& Error)
{
    check(IsInGameThread());
    auto& S=*State;
    const auto Transfer=S.Bytes;
    Error.Reset();
    if (Current() || (Phase()!=EPhase::Copying && Phase()!=EPhase::Retiring)) return Phase();
    const auto Pressure=FOGPhoneWorkPressure::Current();
    if (Pressure.bHold || Pressure.WorkBytes<256*1024)
    {
        if (!S.Worker.IsValid() && !S.bCommitted) return Phase();
        Error=TEXT("Storage work stopped while the device needs to recover.");
        Cancel();
        return Phase();
    }
    if (!S.Worker.IsValid())
    {
        if (S.bCommitted || !MatchLive(Core,Error)) { Cancel(); return Phase(); }
        S.Worker=Async(EAsyncExecution::ThreadPool,[Transfer](){ return Transfer->Prepare(); });
        return Phase();
    }
    if (!S.Worker.IsReady()) return Phase();
    S.bBytesReady=S.Worker.Get();
    S.Worker=TFuture<bool>();
    if (!S.bBytesReady || !Transfer->PairCurrent() || !MatchLive(Core,Error))
    {
        if (Error.IsEmpty()) Error=Transfer->Failure.IsEmpty()?
            TEXT("The storage copies could not be independently verified."):Transfer->Failure;
        Cancel();
        return Phase();
    }
    if (!S.bCommitted)
    {
        FString Raw,Other,OtherRoot,NewUri;
        if (!ReadAuthority(*S.Store,S.Reviewed,Raw,Other,OtherRoot,Error) ||
            !OGAndroidDelivery::Same(S.OriginalJson,Raw))
        {
            if (Error.IsEmpty()) Error=TEXT("The installation receipt changed. Review this revision again.");
            Cancel();
            return Phase();
        }
        bool bOk=false;
        {
            TGuardValue<FOGAndroidStorageMove*> Scope(OGAndroidDelivery::Moving,this);
            bOk=Core.MoveInstalledPackageStorage(S.Reviewed.PackageId,S.ApprovedRoot,S.StorageClass,NewUri,Error);
        }
        S.bBytesReady=false;
        if (!bOk || !S.bCommitted || Transfer->Stop || !OGAndroidDelivery::Same(NewUri,Transfer->Candidate.Logical))
        { Cancel(); return Phase(); }
        // A successful transaction does not carry the earlier readback into
        // deletion. Reopen, compare and hash both copies after finalization.
        S.Phase=EPhase::Retiring;
        S.Worker=Async(EAsyncExecution::ThreadPool,[Transfer](){ return Transfer->VerifyPair(); });
        return Phase();
    }

    TGuardValue<FOGAndroidStorageMove*> Scope(OGAndroidDelivery::Moving,this);
    if (Phase()!=EPhase::Retiring || !FOGLocallyInstalledPackageProvider::VerifyStorageRetirement(
            *S.Store,S.Selected,Transfer->Source.Logical,FString(),&S.Receipt,Error) ||
        !MatchLive(Core,Error) || !FilesCurrent())
    { Cancel(); return Phase(); }

    // Only the exact previously selected leaf is eligible. Keep the parent
    // directory, any neighboring history and either copy on uncertainty.
    const FString Directory=FPaths::GetPath(Transfer->Source.Physical);
    const int Parent=::open(TCHAR_TO_UTF8(*Directory),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    if (Parent<0) { Cancel(); return Phase(); }
    ON_SCOPE_EXIT { ::close(Parent); };
    struct stat Stamp{};
    if (::fstatat(Parent,"content.pak",&Stamp,AT_SYMLINK_NOFOLLOW)!=0 || !Transfer->Source.Matches(Stamp) ||
        !FilesCurrent() || ::unlinkat(Parent,"content.pak",0)!=0)
    { Cancel(); return Phase(); }
    S.Phase=EPhase::Complete;
    return Phase();
}

namespace OGAndroidDelivery
{
struct FArchiveBatch
{
    struct FArchiveInput
    {
        FFile File;
        FString Expected;

        bool Verify(const FThreadSafeBool& Stop) const
        {
            // Retain the original inode throughout the canonical Unreal file
            // read. It must still be the selected regular, single-link file
            // when the worker finishes and again on foreground admission.
            if (Stop || !File.Current()) return false;
            const int Descriptor=::open(TCHAR_TO_UTF8(*File.Physical),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
            if (Descriptor<0) return false;
            ON_SCOPE_EXIT { ::close(Descriptor); };
            struct stat Stamp{};
            return ::fstat(Descriptor,&Stamp)==0 && File.Matches(Stamp) &&
                File.Verify(Expected,Stop) && ::fstat(Descriptor,&Stamp)==0 &&
                File.Matches(Stamp) && !Stop && File.Current();
        }
    };
    TArray<FArchiveInput> Files;
    FThreadSafeBool Stop=false;

    bool Verify() const
    {
        for (const auto& Input:Files)
            if (!Input.Verify(Stop)) return false;
        return !Stop && !Files.IsEmpty();
    }
};
}

struct FOGAndroidPackageAccess::FState
{
    struct FBinding
    {
        int32 Index=INDEX_NONE;
        int32 File=INDEX_NONE;
        int64 IntentRevision=0;
        FString ReceiptKey;
        bool bConsumed=false;
    };
    TWeakObjectPtr<UOGGameCoreSubsystem> Owner;
    IOGWorldStore* Store=nullptr;
    FOGOptionalPackageHost* Host=nullptr;
    uint64 DatabaseEpoch=0;
    FOGPackageDependencyOrder Activation;
    TArray<FOGContentPackageRecord> Export;
    TMap<FOGContentId,FBinding> ById;
    FString SuggestedName;
    EIntent Intent=EIntent::Activate;
    EPhase Phase=EPhase::Checking;
    TSharedPtr<OGAndroidDelivery::FArchiveBatch,ESPMode::ThreadSafe> Batch;
    TFuture<bool> Worker;
    FDelegateHandle Background,Deactivate;
    bool bReady=false,bEntered=false;

    const TArray<FOGContentPackageRecord>& Members() const
    { return Intent==EIntent::Activate?Activation.Records():Export; }
};

FOGAndroidPackageAccess::FOGAndroidPackageAccess() : State(MakeUnique<FState>())
{
    State->Batch=MakeShared<OGAndroidDelivery::FArchiveBatch,ESPMode::ThreadSafe>();
    State->Background=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddRaw(this,&FOGAndroidPackageAccess::Cancel);
    State->Deactivate=FCoreDelegates::ApplicationWillDeactivateDelegate.AddRaw(this,&FOGAndroidPackageAccess::Cancel);
}

FOGAndroidPackageAccess::~FOGAndroidPackageAccess()
{
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(State->Background);
    FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(State->Deactivate);
    Cancel();
}

void FOGAndroidPackageAccess::Cancel()
{
    State->Batch->Stop=true;
    if (State->Phase==EPhase::Checking) State->Phase=EPhase::Stopped;
}

FOGAndroidPackageAccess::EIntent FOGAndroidPackageAccess::Intent() const { return State->Intent; }

FOGAndroidPackageAccess* FOGAndroidPackageAccess::Current()
{ return IsInGameThread()?OGAndroidDelivery::Accessing:nullptr; }

TSharedPtr<FOGAndroidPackageAccess> FOGAndroidPackageAccess::Start(UOGGameCoreSubsystem& Core,
    const FOGContentPackageRecord& Reviewed,EIntent Requested,const FString& Name,FString& Error)
{
    check(IsInGameThread());
    Error.Reset();
    const bool bActivate=Requested==EIntent::Activate;
    if (Current() || OGAndroidDelivery::Moving || OGAndroidDelivery::Committing ||
        !Core.IsCoreReady() || !Core.GetOptionalPackageHost() || !Core.GetWorldStore() ||
        !Reviewed.PackageId.IsValid() || Reviewed.InstallUri.IsEmpty() ||
        Reviewed.InstallUri.StartsWith(TEXT("embedded:"),ESearchCase::CaseSensitive) ||
        !Reviewed.bInstalled || !Reviewed.bValidated || Reviewed.DownloadState!=FName(TEXT("installed")) ||
        (!bActivate && (Name.IsEmpty() || Reviewed.bActivated)))
    { Error=TEXT("Select a current installed archive for this action."); return {}; }
    TSharedPtr<FOGAndroidPackageAccess> Review=MakeShareable(new FOGAndroidPackageAccess());
    auto& S=*Review->State;
    S.Owner=&Core;
    S.Store=Core.GetWorldStore();
    S.Host=Core.GetOptionalPackageHost();
    S.Intent=Requested;
    S.SuggestedName=Name;
    FOGCanonicalReadStamp Before,After;
    if (!S.Store->TryGetCanonicalReadStamp(Before))
    { Error=TEXT("Content review needs a stable World."); return {}; }
    S.DatabaseEpoch=Before.DatabaseEpoch;
    if (bActivate)
    {
        if (!S.Activation.Read(*S.Store,&Reviewed.PackageId,FOGPackageDependencyOrder::EPolicy::Available,Error))
            return {};
    }
    else S.Export.Add(Reviewed); // An inactive archive need not have its providers installed.
    if (S.Members().IsEmpty() || !Matches(S.Members().Last(),Reviewed))
    { Error=TEXT("The selected revision changed before verification."); return {}; }
    FOGPackageManagerService IntentService(*S.Store);
    for (int32 Index=0;Index<S.Members().Num();++Index)
    {
        const auto& Record=S.Members()[Index];
        auto& Binding=S.ById.FindOrAdd(Record.PackageId);
        Binding.Index=Index;
        bool Suppressed=false;
        int64 Tick=-1;
        if (!ReadIntent(*S.Store,Record.PackageId,Binding.IntentRevision,Error) ||
            !IntentService.ReadUserActivationCutoff(Record.PackageId,Suppressed,Tick,Error)) return {};
        if (bActivate && Suppressed && Record.PackageId!=Reviewed.PackageId)
        { Error=TEXT("A required package has been explicitly disabled."); return {}; }
        if (Record.InstallUri.IsEmpty() || Record.InstallUri.StartsWith(TEXT("embedded:"),ESearchCase::CaseSensitive))
            continue;
        FString Raw;
        OGAndroidDelivery::FArchiveBatch::FArchiveInput Input;
        if (!ReadAuthority(*S.Store,Record,bActivate,Raw,Error) || !OGAndroidDelivery::Key(Raw,Binding.ReceiptKey) ||
            !OGAndroidDelivery::BindManagedPak(Record.InstallUri,Input.File))
        { if (Error.IsEmpty()) Error=TEXT("The installed archive has no current file or native receipt."); return {}; }
        Input.Expected=Record.ContentHash.Mid(7).ToLower();
        Binding.File=S.Batch->Files.Add(MoveTemp(Input));
    }
    if (S.Batch->Files.IsEmpty() || !Review->MatchLive(Core,Error) ||
        !S.Store->TryGetCanonicalReadStamp(After) || Before!=After)
    { if (Error.IsEmpty()) Error=TEXT("The selected content changed during review."); return {}; }
    return Review;
}

bool FOGAndroidPackageAccess::MatchLive(UOGGameCoreSubsystem& Core,FString& Error) const
{
    const auto& S=*State;
    FOGCanonicalReadStamp Before,After;
    if (S.Batch->Stop || S.Owner.Get()!=&Core || !Core.IsCoreReady() || Core.GetWorldStore()!=S.Store ||
        Core.GetOptionalPackageHost()!=S.Host || !S.Store->IsOpen() ||
        !S.Store->TryGetCanonicalReadStamp(Before) || Before.DatabaseEpoch!=S.DatabaseEpoch ||
        !FOGWorldRegionManifest::IsPlayerVisible(S.Members().Last(),*S.Store,S.Host,Core.GetCanonicalWorldTick()))
    { Error=TEXT("The selected content is no longer available in this World."); return false; }
    // Ordinary gameplay may advance while a large archive is checked. Bind
    // this operation to the actual records, user decisions and DB lifetime,
    // not to all unrelated World clock or simulation writes.
    for (const auto& Record:S.Members())
    {
        bool Found=false;
        FOGContentPackageRecord Live;
        int64 Revision=0;
        const auto& Binding=S.ById.FindChecked(Record.PackageId);
        if (!S.Store->TryReadContentPackageRecord(Record.PackageId,Found,Live,Error) || !Found ||
            !Matches(Record,Live) || !ReadIntent(*S.Store,Record.PackageId,Revision,Error) ||
            Revision!=Binding.IntentRevision ||
            (S.Intent==EIntent::Activate && !S.Activation.SameEdges(*S.Store,Record.PackageId,Error)))
        { if (Error.IsEmpty()) Error=TEXT("The selected package, its requirements or its activation intent changed."); return false; }
    }
    if (!S.Store->TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("The selected World changed while checking content."); return false; }
    return true;
}

bool FOGAndroidPackageAccess::Owns(const UOGGameCoreSubsystem& Core,const FOGContentId& Id,EIntent Requested) const
{
    const auto& S=*State;
    return Current()==this && S.bReady && !S.Batch->Stop && S.Phase==EPhase::Checking &&
        S.Owner.Get()==&Core && S.Intent==Requested && S.Members().Last().PackageId==Id;
}

bool FOGAndroidPackageAccess::BindActivation(const FOGOptionalPackageHost& Host,const FOGContentId& Id,
    const FOGPackageDependencyOrder& Graph,bool bExplicit,FString& Error)
{
    auto& S=*State;
    if (Current()!=this || !S.bReady || S.bEntered || S.Batch->Stop || !bExplicit ||
        S.Intent!=EIntent::Activate || S.Host!=&Host || S.Members().Last().PackageId!=Id ||
        Graph.Records().Num()!=S.Members().Num())
    { Error=TEXT("The foreground selection does not authorize this activation."); return false; }
    for (int32 Index=0;Index<S.Members().Num();++Index)
    {
        const auto& Record=S.Members()[Index];
        if (!Matches(Record,Graph.Records()[Index]) || !S.Activation.SameEdges(*S.Store,Record.PackageId,Error))
        { if (Error.IsEmpty()) Error=TEXT("The admitted dependency order changed."); return false; }
    }
    S.bEntered=true;
    return true;
}

bool FOGAndroidPackageAccess::StillCurrent(const FOGContentPackageRecord& Record,FString& Error) const
{
    const auto& S=*State;
    const auto* Binding=S.ById.Find(Record.PackageId);
    if (Current()!=this || S.Batch->Stop || !S.bReady || !S.bEntered || !Binding ||
        !Matches(S.Members()[Binding->Index],Record))
    { Error=TEXT("This installation no longer matches the foreground selection."); return false; }
    if (Binding->File==INDEX_NONE) return true;
    const auto& Input=S.Batch->Files[Binding->File];
    FString Raw,Key;
    if (!ReadAuthority(*S.Store,Record,S.Intent==EIntent::Activate,Raw,Error) ||
        !OGAndroidDelivery::Key(Raw,Key) || !OGAndroidDelivery::Same(Key,Binding->ReceiptKey) || !Input.File.Current())
    { if (Error.IsEmpty()) Error=TEXT("The verified archive or its native receipt changed."); return false; }
    return true;
}

bool FOGAndroidPackageAccess::ReadDigest(const FOGContentPackageRecord& Record,const FString& Filename,
    FString& Hash,FString& Error)
{
    if (!StillCurrent(Record,Error)) return false;
    auto& Binding=State->ById.FindChecked(Record.PackageId);
    if (Binding.bConsumed || Binding.File==INDEX_NONE ||
        !OGAndroidDelivery::Same(Filename,State->Batch->Files[Binding.File].File.Logical))
    { Error=TEXT("No unused file verification for the selected installation."); return false; }
    Binding.bConsumed=true;
    Hash=State->Batch->Files[Binding.File].Expected;
    return true;
}

bool FOGAndroidPackageAccess::CanPublish(FString& Error) const
{
    for (const auto& Record:State->Members())
    {
        if (!StillCurrent(Record,Error)) return false;
        const auto& Binding=State->ById.FindChecked(Record.PackageId);
        if (Binding.File!=INDEX_NONE && !Binding.bConsumed)
        { Error=TEXT("Native verification did not consume the complete archive selection."); return false; }
    }
    return true;
}

FOGAndroidPackageAccess::EPhase FOGAndroidPackageAccess::Pump(UOGGameCoreSubsystem& Core,FString& Error)
{
    check(IsInGameThread());
    Error.Reset();
    auto& S=*State;
    if (S.Phase!=EPhase::Checking || Current()) return S.Phase;
    const auto Refuse=[&]()
    {
        S.Batch->Stop=true;
        if (S.Phase==EPhase::Checking) S.Phase=EPhase::Refused;
        if (Error.IsEmpty()) Error=TEXT("The selected content could not be verified. No file was replaced.");
        return S.Phase;
    };
    if (S.Owner.Get()!=&Core || !Core.IsCoreReady() || Core.GetWorldStore()!=S.Store ||
        Core.GetOptionalPackageHost()!=S.Host || OGAndroidDelivery::Moving || OGAndroidDelivery::Committing)
        return Refuse();
    const auto Pressure=FOGPhoneWorkPressure::Current();
    if (Pressure.bHold || Pressure.WorkBytes<256*1024)
    {
        if (!S.Worker.IsValid()) return S.Phase;
        Error=TEXT("Content verification stopped while the device needs to recover.");
        return Refuse();
    }
    if (!S.Worker.IsValid())
    {
        const auto Batch=S.Batch;
        S.Worker=Async(EAsyncExecution::ThreadPool,[Batch]{ return Batch->Verify(); });
        return S.Phase;
    }
    if (!S.Worker.IsReady()) return S.Phase;
    if (!S.Worker.Get() || !MatchLive(Core,Error)) return Refuse();

    // Only the canonical foreground call made here can consume these
    // witnesses. A missing, changed or repeated request fails, never falls
    // back to a game-thread full copy or a cached digest.
    S.bReady=true;
    TGuardValue<FOGAndroidPackageAccess*> Scope(OGAndroidDelivery::Accessing,this);
    const auto& Root=S.Members().Last();
    if (S.Intent==EIntent::Activate)
    {
        if (!Core.ActivateInstalledDefinitionPackage(Root.PackageId,Error)) return Refuse();
        S.Phase=EPhase::Activated;
    }
    else
    {
        S.bEntered=true;
        FString Path;
        FOGContentPackageRecord Selected;
        if (!Core.ResolveInstalledPackageFile(Root.PackageId,Path,Error,&Selected) ||
            !Matches(Root,Selected) || !OGAndroidDelivery::Same(Path,Root.InstallUri) ||
            !MatchLive(Core,Error) || !CanPublish(Error) ||
            !FOGAndroidBackupDocumentBridge::LaunchExport(Path,S.SuggestedName,Error,Root.ContentHash))
            return Refuse();
        S.Phase=EPhase::Picker;
    }
    return S.Phase;
}
#endif
