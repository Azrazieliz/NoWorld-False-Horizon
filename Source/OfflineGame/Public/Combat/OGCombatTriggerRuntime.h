#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Effects/OGTriggerDefinition.h"
#include "Combat/OGCombatTypes.h"
#include "OGCombatTriggerRuntime.generated.h"

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCombatTriggerBinding
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGEntityId OwnerUnitId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGTriggerDefinition Trigger;
    /** Legacy bindings preserve behavior; native passives set their explicit authored rule. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowReactionOrigin=true;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCombatTriggerContext
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName EventType = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGEntityId SourceUnitId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGEntityId TargetUnitId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGContentId SkillId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int64 SourceSequence = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bReactionOrigin=false;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGQueuedTriggeredAction
{
    GENERATED_BODY()

    /** Unique deterministic queue instance inside one battle. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int64 QueueSequence = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGEntityId OwnerUnitId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGContentId TriggerId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGContentId ActionId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int64 SourceSequence = 0;
    UPROPERTY(BlueprintReadOnly) FName EventType;
    UPROPERTY(BlueprintReadOnly) FOGEntityId EventSourceUnitId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId EventTargetUnitId;
    UPROPERTY(BlueprintReadOnly) FOGContentId EventSkillId;
};

using FOGCombatConditionEvaluator =
    TFunction<bool(
        const FOGCombatTriggerBinding&,
        const FOGConditionDefinition&,
        const FOGCombatTriggerContext&)>;

/** Per-event ownership gate, including bindings with no ordinary conditions. */
using FOGCombatTriggerBindingAdmission =
    TFunction<bool(const FOGCombatTriggerBinding&,const FOGCombatTriggerContext&)>;

class OFFLINEGAME_API FOGCombatTriggerRuntime
{
public:
    void SetBindings(TArray<FOGCombatTriggerBinding> InBindings);
    /** Adds only genuinely new exact bindings; queued evidence and sequence
     * counters remain intact. Existing bindings cannot be replaced. */
    bool AppendBindings(const TArray<FOGCombatTriggerBinding>& InBindings,FString& Error);
    void SetConditionEvaluator(FOGCombatConditionEvaluator InEvaluator)
    {
        ConditionEvaluator = MoveTemp(InEvaluator);
    }

    void QueueForEvent(const FOGCombatTriggerContext& Context,const FOGCombatConditionEvaluator* Override=nullptr,
        const FOGCombatTriggerBindingAdmission* Admission=nullptr);
    bool HasSequenceFailure() const { return bSequenceFailure; }
    bool HasQueuedActions() const { return !QueuedActions.IsEmpty(); }
    /** Read-only coverage proof for detached declarative evaluation. */
    const TArray<FOGCombatTriggerBinding>& GetBindings() const { return Bindings; }
    TArray<FOGQueuedTriggeredAction> DrainQueuedActions();
    void Reset();

private:
    friend class FOGNativeCombatCheckpointCodec;
#if WITH_DEV_AUTOMATION_TESTS
    friend struct FOGCombatSequenceBoundaryFixture;
#endif
    bool ConditionsPass(
        const FOGCombatTriggerBinding& Binding,
        const FOGCombatTriggerContext& Context,const FOGCombatConditionEvaluator* Override) const;

    TArray<FOGCombatTriggerBinding> Bindings;
    TArray<FOGQueuedTriggeredAction> QueuedActions;
    FOGCombatConditionEvaluator ConditionEvaluator;
    int64 NextQueueSequence = 0;
    bool bSequenceFailure = false;
};

namespace OGCombatEventNames
{
    inline FName BattleStart()
    {
        static const FName Value(TEXT("OnBattleStart"));
        return Value;
    }

    inline FName Defeat()
    {
        static const FName Value(TEXT("OnDefeat"));
        return Value;
    }

    inline FName Entry()
    {
        static const FName Value(TEXT("OnEntry"));
        return Value;
    }

    inline FName ReserveEntry()
    {
        static const FName Value(TEXT("OnEnterReserve"));
        return Value;
    }
}
