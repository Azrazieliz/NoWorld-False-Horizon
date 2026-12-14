#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGDispatchFactionWarRecords.h"
#include "World/OGStrategyExpansionRecords.h"

class FJsonObject;

class OFFLINEGAME_API FOGDispatchService
{
public:
    explicit FOGDispatchService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    /** Stable identifier of the existing authored World plan and clock resolver. */
    static FName AuthoredResolverKey();
    static bool IsOwnedAuthoredDispatchPolicy(const FString& Text);
    static FOGContentId AuthoredDueContentId(const FOGEntityId& DispatchId);
    /** Resolve canonical ownership even for legacy schedules without explicit scope tags. */
    static bool VerifyAuthoredClockOwnership(IOGWorldStore& Store, const FOGWorldDirectorScheduleRecord& Schedule,
        FName Key, const FOGEntityId& ScopeId, FString& Error);
    /** Optional milestones and recovery belong to the same issued Dispatch. */
    bool AdvanceMission(const FOGEntityId& DispatchId, int64 Tick, int64& OutNextDue, FString& Error);
    bool DescribeMissionConsequences(const FOGEntityId& DispatchId, int64 Tick,
        TSharedPtr<FJsonObject>& Out, FString& Error) const;
    static bool ReadMissionAvailability(IOGWorldStore& Store, const FOGEntityId& DispatchId,
        bool& bReservesParticipants, FString& Error);

    bool StartDispatch(
        const FOGEntityId& OwnerEntityId,
        const FOGEntityId& TargetEntityId,
        EOGDispatchType Type,
        const TArray<FOGEntityId>& ParticipantEntityIds,
        int64 StartWorldTick,
        int64 ResolveWorldTick,
        int32 RiskBps,
        int64 ResolutionSeed,
        FOGEntityId& OutDispatchId,
        FString& OutError);

    bool StartDispatch(
        const FOGEntityId& OwnerEntityId,
        const FOGEntityId& TargetEntityId,
        EOGDispatchType Type,
        const TArray<FOGEntityId>& ParticipantEntityIds,
        int64 StartWorldTick,
        int64 ResolveWorldTick,
        int32 RiskBps,
        int32 RiskToleranceBps,
        const FString& AbortPolicyJson,
        const TArray<FOGDispatchObjectiveRecord>& Objectives,
        const TArray<FOGDispatchConstraintRecord>& Constraints,
        int64 ResolutionSeed,
        FOGEntityId& OutDispatchId,
        FString& OutError);

    /**
     * Compatibility finalizer for simple content. Rich mission content should
     * use ResolveDispatchWithPolicy so mandatory objectives/constraints cannot
     * be silently bypassed.
     */
    bool ResolveDispatch(
        const FOGEntityId& DispatchId,
        int64 CurrentWorldTick,
        bool bSucceeded,
        const FString& ResultJson,
        FOGDispatchRecord& OutDispatch,
        FString& OutError);

    /**
     * Resolver contract order:
     * mandatory objective + hard constraints -> survival/abort policy ->
     * secondary objectives -> compatible opportunities.
     *
     * The runtime refuses a result unless the resolver explicitly confirms the
     * first three gates were evaluated.
     */
    bool ResolveDispatchWithPolicy(
        const FOGEntityId& DispatchId,
        int64 CurrentWorldTick,
        const FOGDispatchResolver& Resolver,
        FOGDispatchRecord& OutDispatch,
        FString& OutError);

private:
    friend class FOGGatheringDispatch;
    static bool ReadOrderReservation(IOGWorldStore& Store, const FOGDispatchRecord& Dispatch,
        bool& bReservesParticipants, FString& Error);
    bool InitializeMissionExecution(const FOGDispatchRecord& Dispatch, const FString& AuthoredPlanJson, FString& Error);
    bool BeginParticipantRecovery(const FOGDispatchRecord& Dispatch, int64 Tick,
        const FOGEntityId& CauseEventId, FString& Error);
    bool StartDispatchWithAuthority(const FOGEntityId& OwnerEntityId,const FOGEntityId& TargetEntityId,
        EOGDispatchType Type,const TArray<FOGEntityId>& ParticipantEntityIds,int64 StartWorldTick,
        int64 ResolveWorldTick,int32 RiskBps,int32 RiskToleranceBps,const FString& AbortPolicyJson,
        const TArray<FOGDispatchObjectiveRecord>& Objectives,const TArray<FOGDispatchConstraintRecord>& Constraints,
        int64 ResolutionSeed,bool bAuthoredOwner,FOGEntityId& OutDispatchId,FString& OutError);
    bool ResolveDispatchWithAuthority(const FOGEntityId& DispatchId,int64 CurrentWorldTick,
        const FOGDispatchResolver& Resolver,bool bAuthoredOwner,FOGDispatchRecord& OutDispatch,FString& OutError);
    IOGWorldStore& Store;
};
