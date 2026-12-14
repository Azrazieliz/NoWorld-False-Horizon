#pragma once

#include "CoreMinimal.h"
#include "Combat/OGTurnBattle.h"
#include "Content/OGDefinitionLibrary.h"
#include "Persistence/OGWorldStore.h"
#include "Components/ActorComponent.h"
#include "Engine/DataAsset.h"
#include "OGNativeTurnAgentComponent.generated.h"

class IOGWorldStore;
class UOGGameCoreSubsystem;
class UOGCanonicalCombatActorBindingComponent;
class UOGNativeCombatAbility;
class UOGCharacterGameplayDefinition;
class FOGOptionalPackageHost;
class AController;
class AAIController;

UENUM(BlueprintType)
enum class EOGNativeTurnTarget : uint8
{
    Self, FirstEnemy, LowestHealthEnemy, HighestAttackEnemy,
    LowestHealthAlly, AllActiveEnemies, AllActiveAllies, DefeatedAlly
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeTurnRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName RuleId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 Priority = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId SkillId;
    /** Exact installed ordinary effect definition; special kit executors may already be installed. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TSoftObjectPtr<UOGNativeCombatAbility> NativeAbility;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) EOGNativeTurnTarget Targets = EOGNativeTurnTarget::FirstEnemy;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bIncludeSelf = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName RequiredPhase;
    /** Shared real-state predicate evaluated against the actual selected recipients. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGNativeMechanicalCondition Condition;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bUseOwnHealthWindow = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0", ClampMax="10000")) int32 MinimumOwnHealthBps = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0", ClampMax="10000")) int32 MaximumOwnHealthBps = 10000;
    /** Authored command context, e.g. an exact Ultimate branch; never damage calculated by AI. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FString ResolutionJson = TEXT("{}");
};

/** An authored individual retreat decision using the encounter's physical rule.
 * It grants no command over allies and creates no destination or movement capability. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeWorldWithdrawalRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RuleId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Priority=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId EncounterRuleId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RequiredPhase;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeMechanicalCondition Condition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireEveryOpponent=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName DestinationTag;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float NavigationAcceptanceRadiusCentimeters=0;
};

UENUM(BlueprintType)
enum class EOGNativeHeldCastConditionTarget : uint8 { Self, AcceptedFocus, AnyAcceptedTarget, EveryAcceptedTarget };

/** An authored response while this body still owns an accepted World cast.
 * It selects another existing policy rule; the native receiver continues to
 * own cancellation windows, readiness, costs and real physical execution. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeWorldHeldCastRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RuleId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Priority=0;
    /** Empty considers any actual held skill; otherwise match this exact one. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId HeldSkillId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RequiredPhase;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeHeldCastConditionTarget ConditionTarget=EOGNativeHeldCastConditionTarget::Self;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeMechanicalCondition Condition;
    /** Settled authored delivery steps; completion does not assert that a body was hit. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumCompletedSteps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireAllStepsComplete=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ReplacementRuleId;
};

/** Source-authored decisions for one exact NPC Identity/kit. No default attacks or damage. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGNativeTurnPolicy : public UDataAsset
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId IdentityId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId VersionId;
    /** These exact string fields already exist in the canonical NPC entity JSON. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName CanonicalIdentityField;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName CanonicalVersionField;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName CanonicalLifeField;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FString RequiredLifeValue;
    /** Optional canonical string state used by authored boss/encounter phases. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName CanonicalPhaseField;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0")) float DecisionDelaySeconds = 0.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGNativeTurnRule> Rules;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGNativeWorldWithdrawalRule> WorldWithdrawalRules;
    /** Empty preserves the existing behavior of finishing the held cast. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGNativeWorldHeldCastRule> WorldHeldCastRules;

    /** Returns the exact policy and source ownership; keep the lease while using it. */
    static UOGNativeTurnPolicy* ResolveOwnedSource(const TSoftObjectPtr<UOGNativeTurnPolicy>& Explicit,
        const UOGCharacterGameplayDefinition* Kit,FOGOptionalPackageHost* Host,
        TUniquePtr<FOGDefinitionConsumerLease>& OutLease,FString& Error);
    bool Validate(FString& Error) const;
    bool MatchesSource(const FOGContentId& Identity,const FOGContentId& Version) const;
    bool ReadCanonicalActorState(IOGWorldStore& Store,const FOGCombatUnitState& Unit,
        const FOGEntityId& LocalRuler,bool bAllowOwnedCompanion,FName& Phase,FString& Error) const;
    /** Pure selection. Caller verifies the canonical NPC and native physical body separately. */
    bool BuildDecision(const FOGTurnBattleState& State, const FOGEntityId& SourceId,
        FName CanonicalPhase, FOGResolvedCombatAction& Out, FName& OutRule, FString& Error,
        const TSet<FName>* ExcludedRules = nullptr,FName RequiredRule=NAME_None) const;
};

/** Drives only a configured real opponent's own turns in the GameCore-owned battle. */
UCLASS(ClassGroup=(OfflineGame), meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGNativeTurnAgentComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UOGNativeTurnAgentComponent();
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Combat|AI") TSoftObjectPtr<UOGNativeTurnPolicy> Policy;
    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Combat|AI") FString Status;
    /** Called by the real encounter factory after it registers the existing world NPC/unit. */
    UFUNCTION(BlueprintCallable, Category="Combat|AI")
    bool ConfigureBattleUnit(const FOGEntityId& BattleId, const FOGEntityId& UnitId, FString& Error);
    UFUNCTION(BlueprintCallable, Category="Combat|AI") void ReleaseBattleUnit();
    /** Explicit retry after the actual content/authority dependency was repaired. */
    UFUNCTION(BlueprintCallable, Category="Combat|AI") void RetryDecision();
    UFUNCTION(BlueprintCallable, Category="Combat|AI") bool StepOwnTurn(FString& Error);
protected:
    virtual void BeginPlay() override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
    friend class UOGTurnContactActionComponent;
    // Releasing and re-attaching the same policy invalidates its old motion.
    FGuid TurnPolicyGrant;
    UPROPERTY(Transient) TObjectPtr<UOGNativeTurnPolicy> ActivePolicy;
    TUniquePtr<FOGDefinitionConsumerLease> ActivePolicyLease;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    TWeakObjectPtr<UOGCanonicalCombatActorBindingComponent> Body;
    FOGEntityId BoundBattleId;
    FOGEntityId BoundUnitId;
    FOGEntityId LastAutoBattleId;
    FOGEntityId LastAutoUnitId;
    int64 LastAutoAbilityRevision=-1;
    int64 LastAutoDefinitionRevision=-1;
    TOptional<FOGCanonicalReadStamp> LastAutoStamp;
    int64 FailedSequence = -1;
    int64 FailedAbilityRevision = -1;
    TOptional<FOGCanonicalReadStamp> FailedTurnStamp;
    TOptional<FOGCanonicalReadStamp> CurrentDecisionStamp() const;
    void RememberFailedTurn(const FOGTurnBattle& Battle);
    TSet<FOGEntityId> PendingTurnTargetBodies;
    double ReadyAtSeconds = -1.0;
    int64 ObservedSequence = -1;
    TWeakObjectPtr<AController> ObservedController;
    TWeakObjectPtr<AAIController> ApproachController;
    TWeakObjectPtr<AActor> ApproachDestination;
    uint32 ApproachRequestId=0;
    float ApproachAcceptanceRadius=0;
    bool bApproachAllowsPartialPath=false;
    void StopAbilityApproach();
    bool MoveAbilityApproach(AAIController& Controller,AActor& Destination,float AcceptanceRadius,bool AllowPartialPath);
    friend struct FOGNativeCombatExecutionTestAccess;
    bool ObserveHumanControl();
    bool IsTurnDecisionBlocked(const FOGTurnBattle& Battle) const;
    friend class UOGGameCoreSubsystem;
    bool BuildWorldWithdrawalDecision(const FOGTurnBattle&,FName Phase,
        const FOGNativeWorldWithdrawalRule*& Out,FString& Error) const;
    bool StepWorldWithdrawal(FName Phase,bool& Handled,FString& Error);
    bool StepHeldWorldCast(FName Phase,bool& Replaced,FString& Error);
    bool bSubmitting = false;
    bool bAutoBindingEnabled = true;
    bool ReadCanonicalPhase(const FOGCombatUnitState& Unit, FName& OutPhase, FString& Error) const;
    void HandleBattleCommitted(const FOGTurnBattleState& State,const FOGEntityId& Receipt);
    void HandleRuntimeReleasing();
};
