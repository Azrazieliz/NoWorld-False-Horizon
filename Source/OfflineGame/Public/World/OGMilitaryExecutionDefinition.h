#pragma once

#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "World/OGDispatchFactionWarRecords.h"
#include "World/OGTerritoryStateRecords.h"
#include "World/OGStrategyExpansionRecords.h"
#include "OGMilitaryExecutionDefinition.generated.h"

/** Comparisons retain separate capability axes; no universal EffectivePower formula. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGMilitaryCapabilityComparison
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId CapabilityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId OpposingCapabilityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Comparison = FName(TEXT("gte"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 OwnMultiplier = 1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 OpposingMultiplier = 1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber Minimum;
    /** Sum is appropriate for additive capabilities; max for strongest-user/counter axes. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Aggregation = FName(TEXT("sum"));
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGMilitaryNamedContribution
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId CapabilityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber Magnitude;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Aggregation = FName(TEXT("sum"));
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGMilitaryCapabilityChange
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId CapabilityId;
    /** An authored retained fraction, applied only after a matched causal outcome. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RetainedBps = 10000;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber AddedMagnitude;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGMilitaryArmyConsequence
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bOpposingSide = false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 CasualtyBps = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 AdditionalCasualties = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName State;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryCapabilityChange> Capabilities;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> ConsumedResources;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGMilitaryTerritorialConsequence
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Operation;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Mechanism;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ControlStrengthBps = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bDisplaceOpposingClaims = false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bCaptureActiveCore = false;
    /** These conditions use the selected engagement's canonical pre-change
     * inputs, plus explicit aftermath facts projected from its exact losses.
     * Effective control remains independent of winning an engagement. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ControlRequirementsJson;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGMilitaryFacilityConsequence
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Operation;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber Damage;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGMilitaryNamedConsequence
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bOpposingSide = false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName InjuryState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 InjurySeverityBps = 0;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGMilitaryOutcomeRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Outcome;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryCapabilityComparison> Comparisons;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryArmyConsequence> ArmyConsequences;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryTerritorialConsequence> TerritorialConsequences;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryFacilityConsequence> FacilityConsequences;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryNamedConsequence> NamedConsequences;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName FrontState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ObjectiveState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bEndOperation = false;
    /** INDEX_NONE advances sequentially. An explicit index permits authored loops/branches. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 NextPhase = INDEX_NONE;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bResolveWar = false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWarStatus WarStatus = EOGWarStatus::Resolved;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGMilitaryOperationPhase
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName PhaseId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DurationTicks = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bLocalDuration = false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bResolveOnPhysicalCombatReceipt = false;
    /** Zero suspends at the real state until an explicit or causal wake-up. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ReevaluationDelayTicks = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> Costs;
    /** Authored consequence scope used by the existing cumulative offline governor. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RequestedIrreversibleLossBps = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bProtectedCollapse = false;
    /** First eligible rule in authored order. No match remains unresolved. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryOutcomeRule> Outcomes;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGMilitaryCommandDecision
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName DecisionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryCapabilityComparison> Comparisons;
    /** execute / refuse / delay. Execution still requires actual authority and available forces. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Response = FName(TEXT("execute"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ReconsiderationTicks = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bLocalDuration = false;
};

/** Optional source authority for establishing an objective. The command
 * supplies no target: a campaign uses its declared target, a front uses
 * its actual location. This never marks the objective accomplished. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGMilitaryObjectiveContract
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ObjectiveId;
    /** war / front. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Scope;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RequiredWarObjectiveType;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Priority=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGMilitaryOperationPlan
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString CommandRequirementsJson;
    /** Ordered autonomous responses evaluated against command, availability and actual capability facts. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryCommandDecision> CommandDecisions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryNamedContribution> NamedContributions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryOperationPhase> Phases;
    /** Required content tuning; zero permits no newly caused offline irreversible loss. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOfflineNewLossBps = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryObjectiveContract> ObjectiveContracts;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGMilitaryOperationDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGMilitaryOperationDefinition();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGMilitaryOperationPlan Plan;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGArmyConstitutionCapability
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId CapabilityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber FixedMagnitude;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber PerUnitMagnitude;
    /** How compatible detachments combine this axis; independent of casualty handling. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ReinforcementAggregation = FName(TEXT("sum"));
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGArmyConstitutionDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGArmyConstitutionDefinition();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson;
    /** Required for named participants; evaluated with commander/army faction and actual command rights. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString CommanderRequirementsJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> FixedCosts;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> PerUnitCosts;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGArmyConstitutionCapability> Capabilities;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

struct OFFLINEGAME_API FOGMilitaryOperationRequest
{
    FOGEntityId IssuerId, WarId, FrontId, TerritoryId, LocationId;
    FOGContentId DefinitionId, ObjectiveId;
    TArray<FOGEntityId> ArmyIds, OpposingArmyIds;
    TArray<FOGEntityId> FacilityIds;
    /** Existing order when continuing autonomous strategy; invalid issues one atomically. */
    FOGEntityId OrderId;
    /** Empty retains the unambiguous pre-scope selection of an existing
     * objective. New declarations always need explicit source and scope. */
    FName ObjectiveScope;
    bool bDeclareObjective=false;
};

/** Read-only review; no Operation, phase payment, reservation or predicted result. */
struct OFFLINEGAME_API FOGMilitaryOperationReview
{
    TArray<FOGArmyRecord> Armies;
    TArray<FOGArmyCapabilityRecord> Capabilities;
    TArray<FOGProjectResourceCost> InitialCosts;
    TMap<FOGContentId,int64> ResourceBalances;
    bool bForcesAvailable=false;
    int64 InitialDurationTicks=0;
    bool bLocalDuration=false;
    bool bAwaitsPhysicalOutcome=false;
    bool bMayRequest=false;
    FName BlockedReason;
    FString Witness;
};

/** Reassessing an existing order never selects new forces, pays a second
 * time, grants an outcome or reveals the opposing force's live state. */
struct OFFLINEGAME_API FOGMilitaryWaitReview
{
    FOGEntityId OrderId,OperationId,WarId,FrontId,HoldingId,LocationId;
    FOGContentId DefinitionId,ObjectiveId;
    TArray<FOGEntityId> Assigned;
    TArray<FOGProjectResourceCost> Costs;
    TMap<FOGContentId,int64> Balances;
    int32 StageNumber=0;
    int64 DurationTicks=0;
    bool bLocalDuration=false,bAwaitingCommand=false,bAlreadyPaid=false,bCanAsk=false,bDeclaringObjective=false;
    FString Witness;
};
