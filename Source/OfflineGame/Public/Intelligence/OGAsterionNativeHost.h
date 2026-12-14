#pragma once

#include "CoreMinimal.h"
#include "HAL/ThreadSafeBool.h"

class FJsonObject;

/** Host limits are execution grants, never gameplay limits or balancing values. */
struct OFFLINEGAME_API FOGAsterionExecutionGrant
{
    int64 Work=1000000;
    int64 ReadBytes=64*1024*1024;
    int64 OutputBytes=16*1024*1024;
    int64 MemoryBytes=256*1024*1024;
    int32 Depth=128;
    int64 Branches=100000;
    bool Validate(FString& Error) const;
    TSharedPtr<FJsonObject> ToJson() const;
};

struct OFFLINEGAME_API FOGAsterionPinnedSource
{
    FString Path;
    FString Namespace;
    FString Revision;
    FString Sha256;
};

struct OFFLINEGAME_API FOGAsterionKnowledgeQuery
{
    FString Key;
    FString RequestJson;
    int32 MaximumPages=1;
};

/** Built from an admitted definition and actual retained package files on the game thread. */
struct OFFLINEGAME_API FOGAsterionInvocation
{
    FOGAsterionPinnedSource Source;
    TArray<FOGAsterionPinnedSource> Dependencies;
    FString TrustedKeysJson;
    FString Operation;
    FString InputsJson;
    FString Seed;
    TArray<FOGAsterionKnowledgeQuery> KnowledgeQueries;
    FString RequiredAncestorRevision;
    int32 MaximumHistoryRevisions=4096;
    FOGAsterionExecutionGrant Grant;
    int64 ProcessMemoryBytes=0;
};

struct OFFLINEGAME_API FOGAsterionInvocationResult
{
    bool bSucceeded=false;
    bool bCancelled=false;
    FString ReplyJson;
    FString CapabilitiesJson;
    FString OperationalKnowledgeJson;
    FString SourceHistoryJson;
    FString Error;
    /** Host lifecycle blocked admission before opening a native session.
     * Do not pass this outcome to a gameplay fallback or retire the job. */
    bool bHostDeferred=false;
    /** Retained input or safe materialization is unavailable. Reconsider
     * only on an explicit source/lifecycle change, not on unrelated turns. */
    bool bSourceDeferred=false;
};

/** Owned by both the game-thread lifecycle and the worker until ast_close completes. */
class OFFLINEGAME_API FOGAsterionCancellation final
{
public:
    void Cancel();
    bool IsCancelled() const { return bCancelled; }
private:
    friend class FOGAsterionNativeHost;
    FThreadSafeBool bCancelled=false;
    FCriticalSection HandleGuard;
    uint64 Handle=0;
    bool bCancelSent=false;
    TAtomic<bool> bExecuting{false};
};

/** Uses the exact upstream C ABI. Never implements a second Asterion runtime.
 * Calls run off the game thread; WorldStore and UObjects never cross this boundary.
 * The native runtime is inference-only and cannot mutate NoWorld canonical state. */
class OFFLINEGAME_API FOGAsterionNativeHost
{
public:
    static const TCHAR* SourceRevision();
    static const TCHAR* SourceTree();
    static bool IsBundled();
    static FOGAsterionInvocationResult Invoke(const FOGAsterionInvocation& Invocation,
        const TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe>& Cancellation);
    /** A query retains the same source, exact revision, host trust and resource grant. */
    static FOGAsterionInvocationResult Query(const FOGAsterionInvocation& Invocation,
        const FString& QueryJson,const TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe>& Cancellation);
    /** Read one existing CH identity through upstream's admitted signed K07
     * canonical index. NoWorld never parses allocation rules or allocates IDs. */
    static FOGAsterionInvocationResult ReadCanonicalCharacter(const FOGAsterionInvocation& Invocation,
        const FString& CanonicalId,const TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe>& Cancellation);
    static bool ReadProcessMemory(uint64& Maximum,uint64& Live,uint64& Peak);
};
