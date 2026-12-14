#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGItemKnowledgeCharacterRecords.h"
#include "World/OGWorldStateRecords.h"
#include "World/OGKnowledgeExecutionDefinition.h"
#include "World/OGWorldIndividualDefinitions.h"

class UOGGameCoreSubsystem;

class OFFLINEGAME_API FOGCharacterWorldStateService
{
public:
    explicit FOGCharacterWorldStateService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool RecordKnowledge(
        const FOGKnowledgeFactRecord& Fact,
        FString& OutError);

    bool RecordLanguage(
        const FOGEntityLanguageRecord& Language,
        FString& OutError);

    bool RecordSemanticMemory(
        const FOGSemanticMemoryRecord& Memory,
        int64 WorldTick,
        FString& OutError);

    bool PromoteNpc(
        const FOGEntityId& ExistingEntityId,
        const FOGContentId& SimulationTierId,
        int64 WorldTick,
        const FOGEntityId& ReasonEventId,
        const FString& PresentationPackageStateJson,
        FString& OutError);

    bool SetAdultRuntimeContext(
        const FOGCharacterAdultRuntimeStateRecord& State,
        FString& OutError);

    bool CreateHeroicRecord(
        const FOGEntityId& SourceWorldEntityId,
        const FOGContentId& IdentityId,
        const FOGEntityId& DeathEventId,
        const FOGContentId& PatternId,
        int64 WorldTick,
        FOGEntityId& OutRecordId,
        FString& OutError);

    bool GenerateIndividual(const FOGEntityId& SourceEventId,int32 SourceOrdinal,int64 WorldTick,
        FOGEntityId& OutIndividual,FString& OutError,FOGOptionalPackageHost* Host=nullptr);
    bool ReadIndividual(const FOGEntityId& EntityId,int64 WorldTick,FOGWorldIndividualView& Out,FString& OutError) const;
    /** Same exact projection for mechanisms with a const World observation.
     * LifeState, actual availability and a specific capability remain distinct. */
    static bool ReadIndividualAt(const IOGWorldStore& Database,const FOGEntityId& EntityId,
        int64 WorldTick,FOGWorldIndividualView& Out,FString& OutError);
    bool BuildIndividualFacts(const FOGEntityId& EntityId,int64 WorldTick,TSharedPtr<FJsonObject>& Out,FString& OutError) const;
    bool ApplyIndividualRule(const FOGEntityId& EntityId,const FOGContentId& RuleId,const FOGEntityId& SourceEventId,
        const FOGEntityId& RequestId,int64 WorldTick,const FOGWorldStrategicEffectExecutor& Execute,
        bool& bOutApplied,FString& OutError,FOGOptionalPackageHost* Host=nullptr);
    bool ApplyRelationshipRule(const FOGContentId& RuleId,const FOGEntityId& SourceEventId,
        const FOGEntityId& RequestId,int64 WorldTick,const FOGWorldStrategicEffectExecutor& Execute,
        bool& bOutApplied,FString& OutError,FOGOptionalPackageHost* Host=nullptr);
    bool ReadRelationship(const FOGEntityId& First,const FOGEntityId& Second,const FOGContentId& TypeId,
        bool bSymmetric,int64 WorldTick,bool& bOutFound,FString& OutStateJson,FString& OutError) const;
    bool ObserveCanonicalEvent(const FOGEntityId& SourceEventId,int64 WorldTick,
        const FOGWorldStrategicEffectExecutor& Execute,FString& OutError,FOGOptionalPackageHost* Host=nullptr,bool* OutApplied=nullptr,
        TSharedPtr<FJsonObject>* OutAppliedConsequences=nullptr);
    bool AdvanceIndividual(const FOGEntityId& TransitionId,int64 WorldTick,const FOGWorldStrategicEffectExecutor& Execute,
        FString& OutError,FOGOptionalPackageHost* Host=nullptr,bool* OutApplied=nullptr);
    bool RefreshIndividualDeadline(const FOGEntityId& TransitionId,int64 WorldTick,FString& OutError);
    bool DescribeIndividualTransition(const FOGEntityId& TransitionId,int64 WorldTick,TSharedPtr<FJsonObject>& Out,
        FString& OutError,FOGOptionalPackageHost* Host=nullptr) const;
    bool DescribeCanonicalEvent(const FOGEntityId& SourceEventId,int64 WorldTick,TSharedPtr<FJsonObject>& Out,
        FString& OutError,FOGOptionalPackageHost* Host=nullptr) const;
    static bool WatchesIndividualEventType(FName EventType,bool& bOutWatches,FString& OutError,
        FOGOptionalPackageHost* Host=nullptr);
    bool CanCommandIndividual(const FOGEntityId& RulerId,const FOGEntityId& EntityId,int64 WorldTick,
        FName Permission,bool& bOutAllowed,FString& OutError) const;
    bool CanManageIndividual(const FOGEntityId& RulerId,const FOGEntityId& EntityId,int64 WorldTick,
        FName Permission,bool& bOutAllowed,FString& OutError) const;
    bool ListContractIndividuals(const FOGEntityId& RulerId,int64 WorldTick,
        TArray<FOGWorldIndividualView>& Out,FString& OutError) const;
    bool ResolveHeroicPatternAccess(const FOGEntityId& RulerId,const FOGContentId& PatternId,
        const FOGContentId& IdentityId,const FOGContentId& VersionId,int64 WorldTick,bool& bOutAllowed,
        FOGHeroicRecord& OutRecord,FString& OutError,FOGOptionalPackageHost* Host=nullptr) const;

    bool BeginKnowledgeProfile(const FOGEntityId& Owner,const FOGContentId& Definition,int64 Tick,
        FOGEntityId& OutRuntime,FString& Error,FOGOptionalPackageHost* Host=nullptr);
    bool ObserveKnowledgeEvent(const FOGEntityId& SourceEvent,int64 Tick,FString& Error,FOGOptionalPackageHost* Host=nullptr);
    bool WatchesKnowledgeEventType(FName EventType,bool& OutWatches,FString& Error) const;
    bool ObserveKnowledge(const FOGEntityId& Observer,const FOGContentId& Definition,const FOGEntityId& SourceEvent,
        int64 Tick,bool& Changed,FString& Error,FOGOptionalPackageHost* Host=nullptr);
    /** Separate post-publication action, never a dependency of combat settlement. */
    bool ObserveCurrentTurn(UOGGameCoreSubsystem& Core,const FOGEntityId& ExpectedReceipt,int64 Tick,FString& Error);
    bool AdvanceKnowledgeBelief(const FOGEntityId& Belief,int64 Tick,int64& OutNextDue,FString& Error);
    bool AdvanceKnowledgeProfile(const FOGEntityId& Runtime,int64 Tick,int64& OutNextDue,FString& Error,
        FOGOptionalPackageHost* Host=nullptr);
    bool CommunicateKnowledge(const FOGKnowledgeCommunicationRequest& Request,int64 Tick,
        FOGEntityId& OutTransmission,int64& OutNextDue,FString& Error,FOGOptionalPackageHost* Host=nullptr);
    bool AdvanceKnowledgeTransmission(const FOGEntityId& Transmission,int64 Tick,int64& OutNextDue,
        FString& OutcomeJson,FString& Error);
    bool ApplyMemoryOperation(const FOGEntityId& Owner,const TArray<FOGEntityId>& Memories,const FOGContentId& Definition,
        const FOGEntityId& Source,const FOGEntityId& Request,int64 Tick,FOGEntityId& OutMemory,FString& Error,
        FOGOptionalPackageHost* Host=nullptr);
    static bool VerifyKnowledgeReceipt(IOGWorldStore& Store,const FOGKnowledgeFactRecord& Fact,
        int64 Tick,bool& Visible,FString& Error);
    /** Same owner, access and chronology checks as ReadAccessibleMemories,
     * but no resident copy of the owner's entire history during rule scans. */
    static bool VisitAccessibleMemories(IOGWorldStore& Store,const FOGEntityId& Owner,int64 Tick,
        TFunctionRef<bool(const FOGSemanticMemoryRecord&,const TSharedPtr<FJsonObject>&,bool&)> Visit,FString& Error);
    static bool ReadAccessibleMemories(IOGWorldStore& Store,const FOGEntityId& Owner,int64 Tick,
        TArray<FOGSemanticMemoryRecord>& Out,FString& Error);

private:
    bool ApplyMemoryOperationInternal(const FOGEntityId& Owner,const TArray<FOGEntityId>& Memories,const FOGContentId& Definition,
        const FOGEntityId& Source,const FOGEntityId& Request,int64 Tick,FOGEntityId& OutMemory,FString& Error,
        FOGOptionalPackageHost* Host,const FOGEntityId& ReviewId);
    bool ApplyIndividualRuleInternal(const FOGEntityId& EntityId,const FOGContentId& RuleId,const FOGEntityId& SourceEventId,
        const FOGEntityId& RequestId,int64 WorldTick,const FOGWorldStrategicEffectExecutor& Execute,bool& bOutApplied,
        FString& OutError,FOGOptionalPackageHost* Host,const FOGEntityId& CausalActionId);
    IOGWorldStore& Store;
};
