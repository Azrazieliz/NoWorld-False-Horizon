#pragma once

#include "CoreMinimal.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#if PLATFORM_ANDROID
#include <cerrno>
#include <cstdlib>
#include <limits.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#endif

/** Private custody of disposable copies. This never approves a package,
 * revision, digest or execution, nor does a file name constitute evidence. */
namespace OGMaterializedSource
{
inline const TCHAR* Primary() { return TEXT("source.asterion"); }

inline FString RecoveryName(const FGuid& Id)
{ return TEXT("recovered.")+Id.ToString(EGuidFormats::Digits).ToLower()+TEXT(".asterion"); }

inline bool IsRecoveryName(const FString& Name)
{
    FGuid Id;
    return Name.Len()==10+32+9 && FGuid::ParseExact(Name.Mid(10,32),EGuidFormats::Digits,Id) &&
        Id.IsValid() && Name.Equals(RecoveryName(Id),ESearchCase::CaseSensitive);
}

inline FString Directory(const FString& Pin)
{
    return FPaths::Combine(FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()),
        TEXT("IntelligenceSources"),Pin);
}

enum class EEntry { Missing, Directory, File, Unsafe };

// The caller supplies a validated SHA-256 and a fixed or locally generated
// leaf, never an arbitrary path. Check ancestors before reading or writing,
// including Android's physical mapping underneath UE's virtual file API.
inline EEntry Inspect(const FString& Pin,const FString& Leaf,FString* Physical=nullptr)
{
    const FString Root=FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir());
    const FString Relative=Leaf.IsEmpty()?FPaths::Combine(TEXT("IntelligenceSources"),Pin):
        FPaths::Combine(TEXT("IntelligenceSources"),Pin,Leaf);
    const FString Logical=FPaths::Combine(Root,Relative);
    auto& Files=IFileManager::Get();
#if PLATFORM_ANDROID
    const FString Base=Files.ConvertToAbsolutePathForExternalAppForWrite(*Root);
    const FString Mapped=Files.ConvertToAbsolutePathForExternalAppForWrite(*Logical);
    char RealBase[PATH_MAX];
    if (Base.IsEmpty() || Mapped.IsEmpty() || !::realpath(TCHAR_TO_UTF8(*Base),RealBase))
        return EEntry::Unsafe;
    // Some UE Android file layers lowercase the relative component.
    // Accept only the exact corresponding mapping, not a prefix match.
    const FString NativeRelative=Mapped.Equals(FPaths::Combine(Base,Relative),ESearchCase::CaseSensitive)?
        Relative:Relative.ToLower();
    if (!Mapped.Equals(FPaths::Combine(Base,NativeRelative),ESearchCase::CaseSensitive))
        return EEntry::Unsafe;
    FString Path=UTF8_TO_TCHAR(RealBase);
    TArray<FString> Parts;
    NativeRelative.ParseIntoArray(Parts,TEXT("/"),true);
    if (Parts.Num()!=(Leaf.IsEmpty()?2:3)) return EEntry::Unsafe;
    struct stat Stamp{};
    for (int32 Index=0;Index<Parts.Num();++Index)
    {
        Path=FPaths::Combine(Path,Parts[Index]);
        if (::lstat(TCHAR_TO_UTF8(*Path),&Stamp)!=0)
            return errno==ENOENT?EEntry::Missing:EEntry::Unsafe;
        if ((Index<Parts.Num()-1 || Leaf.IsEmpty()) && !S_ISDIR(Stamp.st_mode)) return EEntry::Unsafe;
    }
    if (!Leaf.IsEmpty())
    {
        const FString ReadName=Files.ConvertToAbsolutePathForExternalAppForRead(*Logical);
        char Resolved[PATH_MAX];
        if (!S_ISREG(Stamp.st_mode) || Stamp.st_nlink!=1 || ReadName.IsEmpty() ||
            !::realpath(TCHAR_TO_UTF8(*ReadName),Resolved) ||
            !Path.Equals(UTF8_TO_TCHAR(Resolved),ESearchCase::CaseSensitive)) return EEntry::Unsafe;
    }
    if (Physical) *Physical=Path;
    return Leaf.IsEmpty()?EEntry::Directory:EEntry::File;
#else
    auto& Platform=FPlatformFileManager::Get().GetPlatformFile();
    FString Part=Logical;
    while (!Part.IsEmpty())
    {
        if (Platform.IsSymlink(*Part)==ESymlinkResult::Symlink) return EEntry::Unsafe;
        const FString Parent=FPaths::GetPath(Part);
        if (Parent==Part) break;
        Part=Parent;
    }
    if (Physical) *Physical=Logical;
    if (Files.DirectoryExists(*Logical)) return Leaf.IsEmpty()?EEntry::Directory:EEntry::Unsafe;
    if (Files.FileExists(*Logical)) return Leaf.IsEmpty()?EEntry::Unsafe:EEntry::File;
    return EEntry::Missing;
#endif
}

// Only the owner of the same digest can delay this worker. No global
// publication lock is held during reads or writes, and no dependency is
// materialized while another digest lock is held.
class FPinClaim
{
    using FLock=TSharedPtr<FCriticalSection,ESPMode::ThreadSafe>;
    static FCriticalSection& Guard() { static FCriticalSection Mutex; return Mutex; }
    static TMap<FString,FLock>& Pins() { static TMap<FString,FLock> Active; return Active; }
    FString Key;
    FLock Lock;
    bool bAcquired=false;
public:
    explicit FPinClaim(const FString& Pin) : Key(Pin)
    {
        FScopeLock Scope(&Guard());
        auto& Entry=Pins().FindOrAdd(Pin);
        if (!Entry) Entry=MakeShared<FCriticalSection,ESPMode::ThreadSafe>();
        Lock=Entry;
    }
    FPinClaim(const FPinClaim&)=delete;
    FPinClaim& operator=(const FPinClaim&)=delete;
    bool Acquire(TFunctionRef<bool()> Cancelled)
    {
        while (!Cancelled())
        {
            if (Lock->TryLock()) { bAcquired=true; return true; }
            FPlatformProcess::SleepNoStats(0.01f);
        }
        return false;
    }
    ~FPinClaim()
    {
        if (bAcquired) Lock->Unlock();
        FScopeLock Scope(&Guard());
        Lock.Reset();
        if (const auto* Entry=Pins().Find(Key); Entry && Entry->IsUnique()) Pins().Remove(Key);
    }
};

// One allowance across simultaneous materializations. Only unprivileged
// available space counts. Leave a proportional margin for WorldStore and
// concurrent OS writes, and recheck actual copy and close results anyway.
class FCopySpace
{
    static FCriticalSection& Guard() { static FCriticalSection Mutex; return Mutex; }
    static uint64& Outstanding() { static uint64 Bytes=0; return Bytes; }
    uint64 Held=0;
public:
    FCopySpace()=default;
    FCopySpace(const FCopySpace&)=delete;
    FCopySpace& operator=(const FCopySpace&)=delete;
    bool Reserve(const FString& Path,uint64 Bytes)
    {
        uint64 Available=0;
#if PLATFORM_ANDROID
        struct statvfs Volume{};
        if (::statvfs(TCHAR_TO_UTF8(*Path),&Volume)!=0 || !Volume.f_frsize ||
            Volume.f_bavail>MAX_uint64/Volume.f_frsize) return false;
        Available=static_cast<uint64>(Volume.f_bavail)*Volume.f_frsize;
#else
        uint64 Total=0;
        if (!FPlatformMisc::GetDiskTotalAndFreeSpace(Path,Total,Available)) return false;
#endif
        FScopeLock Scope(&Guard());
        const uint64 Budget=Available-Available/16;
        if (!Bytes || Bytes>=Budget || Outstanding()>=Budget-Bytes) return false;
        Outstanding()+=Bytes;
        Held=Bytes;
        return true;
    }
    ~FCopySpace()
    {
        if (!Held) return;
        FScopeLock Scope(&Guard());
        Outstanding()-=Held;
    }
};
}
