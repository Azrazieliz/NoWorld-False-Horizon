#pragma once

#include "CoreMinimal.h"
#include "HAL/PlatformMisc.h"
#include "Misc/ScopeLock.h"
#if PLATFORM_ANDROID
#include <sys/statvfs.h>
#endif

// One allowance across package and source materializations. Only unprivileged
// available space counts. Leave a proportional margin for WorldStore and
// concurrent OS writes, and recheck actual copy and close results anyway.
class FOGManagedCopySpace
{
    static FCriticalSection& Guard() { static FCriticalSection Mutex; return Mutex; }
    static uint64& Outstanding() { static uint64 Bytes=0; return Bytes; }
    uint64 Held=0;
public:
    FOGManagedCopySpace()=default;
    FOGManagedCopySpace(const FOGManagedCopySpace&)=delete;
    FOGManagedCopySpace& operator=(const FOGManagedCopySpace&)=delete;
    bool Reserve(const FString& Path,uint64 Bytes)
    {
        if (Held || Path.IsEmpty()) return false;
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
    ~FOGManagedCopySpace()
    {
        if (!Held) return;
        FScopeLock Scope(&Guard());
        Outstanding()-=Held;
    }
};
