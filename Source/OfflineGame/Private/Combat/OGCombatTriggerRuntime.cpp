#include "Combat/OGCombatTriggerRuntime.h"
#include "Math/OGCheckedCombatClock.h"
#include "UObject/Class.h"

void FOGCombatTriggerRuntime::SetBindings(
    TArray<FOGCombatTriggerBinding> InBindings)
{
    Bindings = MoveTemp(InBindings);

    Bindings.Sort(
        [](const FOGCombatTriggerBinding& A,
           const FOGCombatTriggerBinding& B)
        {
            const int32 TriggerCompare =
                A.Trigger.TriggerId.Value.Compare(
                    B.Trigger.TriggerId.Value,
                    ESearchCase::CaseSensitive);

            if (TriggerCompare != 0)
            {
                return TriggerCompare < 0;
            }

            return A.OwnerUnitId.ToString().Compare(
                B.OwnerUnitId.ToString(),
                ESearchCase::CaseSensitive) < 0;
        });
}

bool FOGCombatTriggerRuntime::AppendBindings(const TArray<FOGCombatTriggerBinding>& InBindings,FString& Error)
{
    Error.Reset();
    if (bSequenceFailure)
    { Error=TEXT("Trigger bindings cannot be extended after a sequence failure."); return false; }
    auto Combined=Bindings;
    for (const auto& Binding:InBindings)
    {
        if (!Binding.OwnerUnitId.IsValid() || !Binding.Trigger.TriggerId.IsValid() ||
            Binding.Trigger.EventType.IsNone() || Binding.Trigger.ActionIds.IsEmpty())
        { Error=TEXT("An appended trigger requires its actual owner, exact event and executable actions."); return false; }
        const auto* Existing=Combined.FindByPredicate([&](const auto& Row)
        { return Row.OwnerUnitId==Binding.OwnerUnitId && Row.Trigger.TriggerId==Binding.Trigger.TriggerId; });
        if (Existing)
        {
            if (!FOGCombatTriggerBinding::StaticStruct()->CompareScriptStruct(Existing,&Binding,0))
            { Error=TEXT("An admitted trigger binding cannot change during the encounter."); return false; }
        }
        else Combined.Add(Binding);
    }
    // SetBindings sorts only the binding table. It does not reset queued
    // actions, the next sequence, or the installed condition evaluator.
    SetBindings(MoveTemp(Combined));
    return true;
}

void FOGCombatTriggerRuntime::QueueForEvent(
    const FOGCombatTriggerContext& Context,const FOGCombatConditionEvaluator* Override,
    const FOGCombatTriggerBindingAdmission* Admission)
{
    if (Context.EventType.IsNone() || bSequenceFailure)
    {
        return;
    }

    const int64 InitialSequence=NextQueueSequence;
    const int32 InitialSize=QueuedActions.Num();
    for (const FOGCombatTriggerBinding& Binding : Bindings)
    {
        if ((Context.bReactionOrigin && !Binding.bAllowReactionOrigin) ||
            Binding.Trigger.EventType != Context.EventType ||
            (Admission && !(*Admission)(Binding,Context)) ||
            !ConditionsPass(Binding, Context,Override))
        {
            continue;
        }

        for (const FOGContentId& ActionId : Binding.Trigger.ActionIds)
        {
            if (!ActionId.IsValid())
            {
                continue;
            }

            FOGQueuedTriggeredAction Queued;
            if (!OGCheckedCombatClock::TryReserveSequence(NextQueueSequence,Queued.QueueSequence))
            {
                bSequenceFailure=true;
                NextQueueSequence=InitialSequence;
                QueuedActions.SetNum(InitialSize,EAllowShrinking::No);
                return;
            }
            Queued.OwnerUnitId = Binding.OwnerUnitId;
            Queued.TriggerId = Binding.Trigger.TriggerId;
            Queued.ActionId = ActionId;
            Queued.SourceSequence = Context.SourceSequence;
            Queued.EventType=Context.EventType; Queued.EventSourceUnitId=Context.SourceUnitId;
            Queued.EventTargetUnitId=Context.TargetUnitId; Queued.EventSkillId=Context.SkillId;
            QueuedActions.Add(MoveTemp(Queued));
        }
    }
}

TArray<FOGQueuedTriggeredAction>
FOGCombatTriggerRuntime::DrainQueuedActions()
{
    TArray<FOGQueuedTriggeredAction> Result =
        MoveTemp(QueuedActions);
    QueuedActions.Reset();
    return Result;
}

void FOGCombatTriggerRuntime::Reset()
{
    Bindings.Reset();
    QueuedActions.Reset();
    ConditionEvaluator = nullptr;
    NextQueueSequence = 0;
    bSequenceFailure = false;
}

bool FOGCombatTriggerRuntime::ConditionsPass(
    const FOGCombatTriggerBinding& Binding,
    const FOGCombatTriggerContext& Context,const FOGCombatConditionEvaluator* Override) const
{
    if (Binding.Trigger.Conditions.IsEmpty())
    {
        return true;
    }

    const auto& Evaluate=Override?*Override:ConditionEvaluator;
    if (!Evaluate)
    {
        return false;
    }

    for (const FOGConditionDefinition& Condition : Binding.Trigger.Conditions)
    {
        bool bResult =
            Evaluate(
                Binding,
                Condition,
                Context);

        if (Condition.bInvert)
        {
            bResult = !bResult;
        }

        if (!bResult)
        {
            return false;
        }
    }

    return true;
}
