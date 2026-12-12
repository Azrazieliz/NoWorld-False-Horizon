#pragma once

#include "Intelligence/OGIntelligenceDefinition.h"
#include "Intelligence/OGAsterionNativeHost.h"
#include "Persistence/OGWorldStore.h"

class FOGTurnBattle;

/** Scheduling hints only. Prepare always reloads actual canonical source and perspective. */
struct FOGIntelligenceJobHint
{
    FOGEntityId Perspective,Thread;
};
enum class EOGIntelligenceWait : uint8 { Context, Source, Terminal };

struct OFFLINEGAME_API FOGIntelligencePreparedJob
{
    FOGEntityId JobId;
    FOGEntityId PerspectiveId;
    FOGEntityId SourceEventId;
    FOGEntityId ThreadId;
    FString ContextStamp;
    FString GroundingStamp;
    FString ContextJson;
    FString DefinitionFingerprint;
    TStrongObjectPtr<UOGIntelligenceDefinition> Definition;
    TUniquePtr<FOGDefinitionConsumerLease> Consumer;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> ContentConsumers;
    FOGAsterionInvocation Invocation;
};

/** Durable work records live in the existing WorldStore. This service owns no
 * independent simulation clock, authority, resource balance or knowledge truth. */
class OFFLINEGAME_API FOGIntelligenceService
{
public:
    FOGIntelligenceService(IOGWorldStore& InStore,FOGOptionalPackageHost* InHost)
        :Store(InStore),Host(InHost) {}
    /** Bounded append-ledger catch-up; exact persisted cursor commits with new jobs. */
    bool Ingest(int64 Tick,int32 MaximumEvents,FString& Error,bool* bMore=nullptr);
    bool ListPending(TArray<FOGEntityId>& Out,FString& Error) const;
    /** Keyset scan over retained jobs. Limit bounds inspected records, including
     * completed history; Next advances even when no active rows are returned. */
    bool ListPendingPage(const FOGEntityId& After,int32 MaximumExamined,
        TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error,
        TMap<FOGEntityId,FOGIntelligenceJobHint>* Hints=nullptr) const;
    bool Prepare(const FOGEntityId& Job,int64 Tick,int64 ProcessMemoryBytes,
        FOGIntelligencePreparedJob& Out,FString& Error,EOGIntelligenceWait* Wait=nullptr);
    bool RecordPrepared(const FOGIntelligencePreparedJob& Prepared,int64 Tick,FString& Error);
    /** Accept only an exact source-bound, acyclic composition of installed operators. */
    bool Settle(const FOGIntelligencePreparedJob& Prepared,const FOGAsterionInvocationResult& Result,
        int64 Tick,const FOGWorldStrategicEffectExecutor& Execute,FString& Error,FString* DeclinedFormalCandidate=nullptr);
    /** Optional source-bound native inquiry protocol. Only private conditional
     * evidence is persisted; the next invocation receives it for reconsideration.
     * A non-inquiry response is left to ordinary canonical plan settlement. */
    bool EvaluateCombatInquiry(const FOGIntelligencePreparedJob& Prepared,const FOGAsterionInvocationResult& Result,
        const FOGTurnBattle* Battle,int64 Tick,bool& bHandled,bool& bRetry,FString& Error);
    bool EvaluateDispatchInquiry(const FOGIntelligencePreparedJob& Prepared,const FOGAsterionInvocationResult& Result,
        int64 Tick,bool& bHandled,bool& bRetry,FString& Error);
    bool EvaluateDevelopmentInquiry(const FOGIntelligencePreparedJob& Prepared,const FOGAsterionInvocationResult& Result,
        int64 Tick,bool& bHandled,bool& bRetry,FString& Error);
    bool EvaluateDomainInquiry(const FOGIntelligencePreparedJob& Prepared,const FOGAsterionInvocationResult& Result,
        int64 Tick,bool& bHandled,bool& bRetry,FString& Error);
    bool Cancel(const FOGEntityId& Job,int64 Tick,const FString& Reason,FString& Error);
    bool Defer(const FOGIntelligencePreparedJob& Prepared,const FOGAsterionInvocationResult& Result,
        int64 Tick,const FString& Reason,bool& bRetry,FString& Error,const FString& DeclinedFormalCandidate=FString());
    /** Disposable source materialization for the SDK's real filesystem ABI.
     * Caller retains the admitted package consumer while the worker runs. */
    static bool MaterializeSources(FOGAsterionInvocation& Invocation,
        const TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe>& Cancellation,FString& Error);
private:
    bool RevalidatePrepared(const FOGIntelligencePreparedJob& Prepared,int64 Tick,
        TSharedPtr<FJsonObject>& JobState,TSharedPtr<FJsonObject>& CurrentContext,
        FOGWorldEvent& Cause,FString& Error) const;
    bool Observe(UOGIntelligenceDefinition& Definition,const FOGWorldEvent& Event,
        const FOGEntityId& Perspective,int64 Tick,FString& Error);
    bool Context(UOGIntelligenceDefinition& Definition,const FOGEntityId& Perspective,
        const FOGWorldEvent& Event,int64 Tick,TSharedPtr<FJsonObject>& Out,FString& Error,
        TArray<TUniquePtr<FOGDefinitionConsumerLease>>* ContentConsumers=nullptr) const;
    IOGWorldStore& Store;
    FOGOptionalPackageHost* Host=nullptr;
};
