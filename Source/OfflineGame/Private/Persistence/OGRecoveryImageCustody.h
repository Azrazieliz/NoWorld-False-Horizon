#pragma once

#include "CoreMinimal.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Paths.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"

// Private recovery predicates. These are transient byte witnesses, not a new
// catalog hash format, a substitute for SQLite backup, or restore authority.
namespace OGRecoveryImageCustody
{
inline bool PlainPath(const FString& Path)
{
    if (Path.IsEmpty()) return false;
    FString Part = FPaths::ConvertRelativePathToFull(Path);
    FPaths::NormalizeFilename(Part);
    if (Part.IsEmpty() || !FPaths::CollapseRelativeDirectories(Part)) return false;
    IPlatformFile& Platform = FPlatformFileManager::Get().GetPlatformFile();
    while (!Part.IsEmpty())
    {
        if (Platform.IsSymlink(*Part) == ESymlinkResult::Symlink) return false;
        const FString Parent = FPaths::GetPath(Part);
        if (Parent == Part) break;
        Part = Parent;
    }
    return true;
}

inline bool PlainDatabasePaths(const FString& Path)
{
    for (const TCHAR* Suffix : {TEXT(""), TEXT("-wal"), TEXT("-shm"), TEXT("-journal")})
    {
        const FString Item = Path + Suffix;
        if (!PlainPath(Item) || IFileManager::Get().DirectoryExists(*Item)) return false;
    }
    return true;
}

inline bool Standalone(const FString& Path)
{
    IFileManager& Files = IFileManager::Get();
    if (!PlainDatabasePaths(Path) || !Files.FileExists(*Path) || Files.FileSize(*Path) <= 0) return false;
    // A read-only reopen can leave a zero length WAL and an SHM index. Neither
    // supplies database pages. A non-empty WAL or journal changes the image.
    for (const TCHAR* Suffix : {TEXT("-wal"), TEXT("-journal")})
    {
        const FString Item = Path + Suffix;
        if (Files.FileExists(*Item) && Files.FileSize(*Item) != 0) return false;
    }
    return true;
}

inline bool Measure(const FString& Path, FString& Digest)
{
    FString Ignored;
    const int64 Size = IFileManager::Get().FileSize(*Path);
    return Size >= 0 && PlainPath(Path) &&
        FOGLocallyInstalledPackageProvider::HashFileSha256(Path, Digest, Ignored) &&
        Digest.Len() == 64 && PlainPath(Path) && IFileManager::Get().FileSize(*Path) == Size;
}

struct FStandaloneImage
{
    bool Capture(const FString& Path, FString& Error)
    {
        Digest.Reset();
        if (!Standalone(Path) || !Measure(Path, Digest) || !Standalone(Path))
        {
            Digest.Reset();
            Error = TEXT("A protected World image is not a standalone, readable database. Recovery files were retained.");
            return false;
        }
        return true;
    }

    bool Matches(const FString& Path, FString& Error) const
    {
        FString Actual;
        if (Digest.IsEmpty() || !Standalone(Path) || !Measure(Path, Actual) ||
            !Actual.Equals(Digest, ESearchCase::CaseSensitive) || !Standalone(Path))
        {
            Error = TEXT("A protected World image, its location or SQLite sidecars changed. Recovery files were retained.");
            return false;
        }
        return true;
    }

private:
    FString Digest;
};

// For a live source compare all durable bytes, excluding SQLite's process-local
// shared-memory index and equivalent absent/empty journals. For unreadable
// originals even those files must be archived and compared byte for byte.
struct FFileFamily
{
    bool Capture(const FString& Path, bool bRaw, FString& Error, bool bAllowOrphans = false)
    {
        Published.Reset();
        bIncludeAll = bRaw;
        bIncludeOrphans = bRaw && bAllowOrphans;
        if (!Observe(Path, Published))
        {
            Published.Reset();
            Error = TEXT("A World file or journal cannot be identified. No replacement was authorized.");
            return false;
        }
        return true;
    }

    bool Matches(const FString& Path, FString& Error) const
    {
        TMap<FString, FString> Current;
        if (!Published.IsEmpty() && Observe(Path, Current) && Current.Num() == Published.Num())
        {
            bool bExact = true;
            for (const auto& Pair : Published)
            {
                const FString* Actual = Current.Find(Pair.Key);
                if (!Actual || !Pair.Value.Equals(*Actual, ESearchCase::CaseSensitive))
                { bExact = false; break; }
            }
            if (bExact) return true;
        }
        Error = TEXT("The prior World or its SQLite journals changed. Recovery evidence was retained.");
        return false;
    }

    bool MatchesFile(const FString& Path, const FString& Suffix) const
    {
        const FString* Expected = Published.Find(Suffix);
        FString Actual;
        return Expected && Measure(Path + Suffix, Actual) && Actual.Equals(*Expected, ESearchCase::CaseSensitive);
    }

    // Used only to reuse a partial quarantine across retries. The full digest
    // of every file is still required; an occupied mismatching path is retained.
    FString StorageKey() const
    {
        FString Key;
        for (const TCHAR* Suffix : {TEXT(""), TEXT("-wal"), TEXT("-shm"), TEXT("-journal")})
        {
            const FString* Digest = Published.Find(Suffix);
            Key += Digest ? Digest->Left(16) : TEXT("-");
            Key += TEXT("_");
        }
        return Key;
    }

    bool Contains(const FString& Suffix) const { return Published.Contains(Suffix); }

private:
    bool Observe(const FString& Path, TMap<FString, FString>& Out) const
    {
        if (!PlainDatabasePaths(Path)) return false;
        IFileManager& Files = IFileManager::Get();
        for (const TCHAR* Suffix : {TEXT(""), TEXT("-wal"), TEXT("-shm"), TEXT("-journal")})
        {
            const FString Item = Path + Suffix;
            if (!Files.FileExists(*Item)) continue;
            if (!bIncludeAll && Suffix[0] &&
                (FCString::Strcmp(Suffix, TEXT("-shm")) == 0 || Files.FileSize(*Item) == 0)) continue;
            FString Digest;
            if (!Measure(Item, Digest)) return false;
            Out.Add(Suffix, MoveTemp(Digest));
        }
        return (Out.Contains(TEXT("")) || (bIncludeOrphans && !Out.IsEmpty())) && PlainDatabasePaths(Path);
    }

    TMap<FString, FString> Published;
    bool bIncludeAll = false;
    bool bIncludeOrphans = false;
};
}
