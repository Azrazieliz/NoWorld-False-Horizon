#include "Runtime/OGAndroidDeliveryCopy.h"

#if PLATFORM_ANDROID
#include "Runtime/OGAuthenticatedPackageDelivery.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGManagedCopySpace.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"
#include "Runtime/OGPlayerRetainedContentRevision.h"
#include "Runtime/OGSignedDeliverySet.h"
#include "Async/Async.h"
#include "HAL/FileManager.h"
#include "HAL/ThreadSafeBool.h"
#include "IPlatformCrypto.h"
#include "Misc/Paths.h"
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
    bool Current() const
    {
        if (Logical.IsEmpty() || Physical.IsEmpty()) return false;
        const FString ReadName=IFileManager::Get().ConvertToAbsolutePathForExternalAppForRead(*Logical);
        char Real[PATH_MAX];
        struct stat Observed{};
        return !ReadName.IsEmpty() && ::realpath(TCHAR_TO_UTF8(*ReadName),Real) &&
            Same(Physical,UTF8_TO_TCHAR(Real)) && ::lstat(Real,&Observed)==0 && SameObject(Observed) &&
            Observed.st_size==Stamp.st_size && Observed.st_mtim.tv_sec==Stamp.st_mtim.tv_sec &&
            Observed.st_mtim.tv_nsec==Stamp.st_mtim.tv_nsec && Observed.st_ctim.tv_sec==Stamp.st_ctim.tv_sec &&
            Observed.st_ctim.tv_nsec==Stamp.st_ctim.tv_nsec;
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

struct FOGAndroidDeliveryCopy::FData
{
    FString EnvelopeKey,Root,Failure;
    FOGTrustedOptionalPackageInstall Expected;
    OGAndroidDelivery::FFile Source,Candidate;
    FThreadSafeBool Stop=false;
    bool bClaimed=false,bOwnsCandidate=false,bKeepCandidate=false;
    bool bRetainedRepair=false;
    bool bSourceVerified=false,bCandidateVerified=false;

    ~FData()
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
        return Candidate.Verify(Expected.Sha256.ToLower(),Stop);
    }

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
        bCandidateVerified=CopyFresh(Parent);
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
    {
        FScopeLock Scope(&OGAndroidDelivery::ClaimLock);
        if (OGAndroidDelivery::InFlight.Contains(Task->EnvelopeKey))
        { Error=TEXT("A previous copy is still closing. Try again after it stops."); return false; }
        OGAndroidDelivery::InFlight.Add(Task->EnvelopeKey);
        Task->bClaimed=true;
    }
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
#endif
