#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGDispatchFactionWarRecords.h"
#include "World/OGStrategyExpansionRecords.h"
#include "World/OGMilitaryExecutionDefinition.h"

class FJsonObject;

class OFFLINEGAME_API FOGFactionWarService
{
public:
    explicit FOGFactionWarService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool FormAlliance(
        const FOGEntityId& FactionA,
        const FOGEntityId& FactionB,
        int64 WorldTick,
        FString& OutError);

    bool BreakAlliance(
        const FOGEntityId& FactionA,
        const FOGEntityId& FactionB,
        int64 WorldTick,
        FString& OutError);

    bool SetSupport(
        const FOGEntityId& SupportingFaction,
        const FOGEntityId& SupportedFaction,
        bool bActive,
        int64 WorldTick,
        FString& OutError);

    bool SetSubordination(
        const FOGEntityId& SubordinateFaction,
        const FOGEntityId& OverlordFaction,
        bool bActive,
        int64 WorldTick,
        FString& OutError);

    /**
     * No Casus Belli or treaty prerequisite. If the factions were allied, the
     * alliance is explicitly broken as part of the same transaction.
     */
    bool DeclareWar(
        const FOGEntityId& AttackerFaction,
        const FOGEntityId& DefenderFaction,
        FName ObjectiveType,
        const FOGEntityId& ObjectiveTargetEntityId,
        int64 WorldTick,
        FOGEntityId& OutWarId,
        FString& OutError);

    /**
     * Called only after actual strategic/world resolution. This is not a
     * universal "negotiate peace now" command.
     */
    bool ResolveWar(
        const FOGEntityId& WarId,
        EOGWarStatus FinalStatus,
        int64 WorldTick,
        const FString& ResolutionJson,
        FString& OutError);

    bool CreateWarFront(
        const FOGEntityId& WarId,
        const FOGEntityId& LocationId,
        const FOGEntityId& RealityId,
        int64 WorldTick,
        const FString& StateJson,
        FOGEntityId& OutFrontId,
        FString& OutError);

    bool SetWarObjective(
        const FOGWarObjectiveRecord& Objective,
        FString& OutError);

    bool IssueWarOrder(
        const FOGEntityId& WarId,
        const FOGEntityId& FrontId,
        const FOGEntityId& IssuerEntityId,
        const FOGEntityId& RecipientEntityId,
        const FOGContentId& IntentId,
        const FString& ConstraintsJson,
        int64 WorldTick,
        FOGEntityId& OutOrderId,
        FString& OutError);

    /**
     * Outcomes such as obeyed / reinterpreted / delayed / refused / disobeyed
     * are recorded explicitly. The original order intent/constraints remain.
     */
    bool RecordWarOrderOutcome(
        const FOGEntityId& OrderId,
        FName OutcomeState,
        const FString& OutcomeJson,
        int64 WorldTick,
        FString& OutError);

    bool JoinWar(
        const FOGEntityId& WarId,
        const FOGEntityId& FactionId,
        int32 SideIndex,
        bool bPrimary,
        int64 WorldTick,
        FString& OutError);

    bool LeaveWar(
        const FOGEntityId& WarId,
        const FOGEntityId& FactionId,
        FName Reason,
        int64 WorldTick,
        FString& OutError);

    /** Constitutes aggregate forces from actual resources and installed capability definitions. */
    bool ConstituteArmy(const FOGEntityId& IssuerId,const FOGEntityId& FactionId,
        const FOGEntityId& LocationId,const FOGContentId& DefinitionId,int64 Headcount,
        const TArray<FOGEntityId>& Commanders,int64 WorldTick,FOGEntityId& OutArmyId,FString& OutError);

    bool StartMilitaryOperation(const FOGMilitaryOperationRequest& Request,int64 WorldTick,
        FOGEntityId& OutOperationId,int64& OutDueWorldTick,FString& OutError);
    bool ReviewMilitaryOperation(const FOGMilitaryOperationRequest& Request,int64 WorldTick,
        FOGOptionalPackageHost* Host,FOGMilitaryOperationReview& Out,FString& OutError);
    bool ReviewMilitaryWait(const FOGEntityId& Owner,const FOGEntityId& War,const FOGEntityId& Holding,
        const FOGEntityId& Order,int64 At,FOGOptionalPackageHost* Host,FOGMilitaryWaitReview& Out,FString& Error);
    bool StartPendingMilitaryOrder(const FOGEntityId& OrderId,int64 WorldTick,
        FOGEntityId& OutOperationId,int64& OutDueWorldTick,FString& OutError);
    bool ObservePhysicalCombatReceipt(const FOGEntityId& ReceiptId,int64 WorldTick,FString& OutError);
    bool RefreshMilitaryDeadline(const FOGEntityId& OperationId,int64 WorldTick,FString& OutError);
    bool DescribeMilitaryConsequences(const FOGEntityId& OperationId,int64 WorldTick,bool bOffline,
        TSharedPtr<FJsonObject>& Out,FString& OutError);
    /** Invoked by the existing canonical Director/clock. Negative NextDue means terminal. */
    bool AdvanceMilitaryOperation(const FOGEntityId& OperationId,int64 WorldTick,bool bOffline,
        int64& OutNextDueWorldTick,FString& OutOutcomeJson,FString& OutError);

    /** Update fronts through a recorded physical/strategic outcome, retaining history. */
    bool EvolveFront(const FOGEntityId& FrontId,const FOGEntityId& CauseEventId,
        const FOGEntityId& LocationId,const FOGEntityId& RealityId,FName State,
        int64 WorldTick,FString& OutError);

private:
    friend class FOGWorldStrategicRuntime;
    bool ReconsiderMilitaryOrder(const FOGEntityId& Owner,const FOGEntityId& War,const FOGEntityId& Holding,
        const FOGEntityId& Order,const FOGEntityId& Operation,const FOGEntityId& CommandReceipt,
        const FString& Witness,int64 At,FOGOptionalPackageHost* Host,FString& Error);
    static void CanonicalizeAlliancePair(
        FOGEntityId& InOutA,
        FOGEntityId& InOutB);

    IOGWorldStore& Store;
};
