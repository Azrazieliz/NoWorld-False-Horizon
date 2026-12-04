#include "Combat/OGRulerTurnCommand.h"

#include "Combat/OGTurnBattle.h"
#include "Dom/JsonObject.h"
#include "Persistence/OGWorldStore.h"
#include "Serialization/JsonSerializer.h"

bool UOGRulerTurnCommand::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System != SystemId() || DisplayName.IsEmpty() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        (!RequiredRulerSkill.IsEmpty() && !RequiredRulerSkill.IsValid()) ||
        (RequiredRulerSkill.IsEmpty() != RequiredSkillState.IsNone()) ||
        static_cast<uint8>(Targets) > static_cast<uint8>(EOGRulerTurnCommandTargets::ActiveOpponents) ||
        ActionValueDelta == 0 || RechargeTurns < 0 || MaxUses < 0 ||
        (!CostsResource.IsEmpty() && (!CostsResource.IsValid() || ResourceAmount <= 0)) ||
        (CostsResource.IsEmpty() && ResourceAmount != 0))
    {
        Error = TEXT("A Ruler Command needs its original source, target rule, timeline change and any required skill or cost terms.");
        return false;
    }
    return true;
}

bool UOGRulerTurnCommand::IsKnownTo(const IOGWorldStore& Store, const FOGEntityId& Ruler,
    bool& bKnown, FString& Error) const
{
    bKnown = RequiredRulerSkill.IsEmpty();
    if (bKnown) return true;
    TArray<FOGEntitySkillRecord> Skills;
    if (!Store.ListEntitySkills(Ruler, Skills, Error)) return false;
    bKnown = Skills.ContainsByPredicate([&](const auto& Skill)
        { return Skill.SkillId == RequiredRulerSkill && Skill.CurrentState == RequiredSkillState; });
    return true;
}

bool FOGTurnBattle::ApplyRulerTimelineCommand(const FOGEntityId& Ruler,
    const UOGRulerTurnCommand& Definition, const TArray<FOGEntityId>& Targets, FString& Error)
{
    if (State.Status != EOGTurnBattleStatus::Running || State.ExecutionMode != EOGCombatExecutionMode::Turn ||
        !Ruler.IsValid() || !State.RulerCommandSlots.Contains(Definition.DefinitionId) || Targets.IsEmpty() ||
        !PendingTriggeredActions.IsEmpty() || !OutstandingTriggeredActionSequences.IsEmpty())
    {
        Error = TEXT("This command requires its authorised Turn decision.");
        return false;
    }
    FOGCombatLogEvent Event;
    Event.Type = EOGCombatLogEventType::ActionResolved;
    Event.SourceUnitId = Ruler;
    Event.SkillId = Definition.DefinitionId;
    Event.TargetUnitId = Targets[0];
    for (const FOGEntityId& Target : Targets)
        if (auto* Unit = FindMutableUnit(Target))
            ShiftNativeActionValue(*Unit, Definition.ActionValueDelta, Event.TimelineChanges);
    if (Event.TimelineChanges.IsEmpty())
    {
        Error = TEXT("This command would leave the current timeline unchanged.");
        return false;
    }
    auto Context = MakeShared<FJsonObject>();
    Context->SetBoolField(TEXT("ruler_command"), true);
    if (!FJsonSerializer::Serialize(Context, TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    {
        Error = TEXT("Could not save the Ruler Command timeline event.");
        return false;
    }
    Log.Append(MoveTemp(Event));
    auto& Used = State.RulerCommandUses.FindOrAdd(Definition.DefinitionId);
    ++Used;
    if (Definition.RechargeTurns > 0)
    {
        const int64 RemainingCapacity = MAX_int64 - State.ResolvedOrdinaryTurns;
        State.RulerCommandReadyAt.Add(Definition.DefinitionId,
            State.ResolvedOrdinaryTurns + FMath::Min<int64>(RemainingCapacity, Definition.RechargeTurns));
    }
    return true;
}
