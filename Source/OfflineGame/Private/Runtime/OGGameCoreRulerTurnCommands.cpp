#include "Runtime/OGGameCoreSubsystem.h"

#include "Combat/OGRulerTurnCommand.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGTerritoryControlService.h"

namespace
{
const UOGRulerTurnCommand* FindCommand(const FOGContentId& Id)
{
    const auto* Library = UOGDefinitionLibrary::Get();
    return Library ? Cast<UOGRulerTurnCommand>(Library->Resolve(UOGRulerTurnCommand::SystemId(), Id)) : nullptr;
}

bool ReadCommand(IOGWorldStore& Store, const FOGTurnBattleState& State, const FOGEntityId& Ruler,
    int32 Team, const UOGRulerTurnCommand& Definition, const FOGEntityId& Focus, int64 Tick,
    FOGRulerTurnCommandView& Out, FString& Error)
{
    Out.Id = Definition.DefinitionId;
    Out.Name = Definition.DisplayName.ToString();
    const int32 Used = State.RulerCommandUses.FindRef(Out.Id);
    const int64 Ready = State.RulerCommandReadyAt.FindRef(Out.Id);
    if (Used == MAX_int32 || (Definition.MaxUses > 0 && Used >= Definition.MaxUses))
    {
        Out.Reason = TEXT("This command's encounter uses are spent.");
        return true;
    }
    if (Ready > State.ResolvedOrdinaryTurns)
    {
        Out.Reason = FString::Printf(TEXT("Ready after %lld more turns."),
            static_cast<long long>(Ready - State.ResolvedOrdinaryTurns));
        return true;
    }

    TArray<FOGEntitySkillRecord> Skills;
    if (!Store.ListEntitySkills(Ruler, Skills, Error)) return false;
    if (!Skills.ContainsByPredicate([&](const auto& Skill)
        { return Skill.SkillId == Definition.RequiredRulerSkill && Skill.CurrentState == Definition.RequiredSkillState; }))
    {
        Out.Reason = TEXT("The Ruler needs the required skill state.");
        return true;
    }

    if (Definition.RequiredSecuredLocation.IsValid())
    {
        TArray<FOGTerritoryClaimRecord> Claims;
        if (!Store.ListActiveClaimsForLocation(Definition.RequiredSecuredLocation, Claims, Error)) return false;
        bool bControls = false;
        for (const auto& Claim : Claims)
        {
            if (Claim.RulerId != Ruler) continue;
            FOGTerritoryEffectiveControlResult Control;
            if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(
                Claim.TerritoryId, Tick, Control, Error)) return false;
            if (!Control.bContested && Control.EffectiveRulerIds.Contains(Ruler))
            {
                bControls = true;
                break;
            }
        }
        if (!bControls)
        {
            Out.Reason = TEXT("The required location is no longer secured.");
            return true;
        }
    }

    if (Definition.ResourceAmount > 0)
    {
        bool bFound = false;
        int64 Balance = 0;
        if (!Store.TryReadResourceBalance(Ruler, Definition.CostsResource, bFound, Balance, Error)) return false;
        if (!bFound || Balance < Definition.ResourceAmount)
        {
            Out.Reason = TEXT("The command's resource cost is unavailable.");
            return true;
        }
    }

    const bool bAlly = Definition.Targets == EOGRulerTurnCommandTargets::SelectedAlly ||
        Definition.Targets == EOGRulerTurnCommandTargets::ActiveAllies;
    const bool bArea = Definition.Targets == EOGRulerTurnCommandTargets::ActiveAllies ||
        Definition.Targets == EOGRulerTurnCommandTargets::ActiveOpponents;
    for (const auto& Unit : State.Units)
        if (Unit.IsLivingFieldTarget() && (Unit.TeamIndex == Team) == bAlly && (bArea || Unit.UnitEntityId == Focus))
            Out.Targets.Add(Unit.UnitEntityId);
    Out.bAvailable = !Out.Targets.IsEmpty();
    if (!Out.bAvailable) Out.Reason = bArea ? TEXT("No eligible field participants.") : TEXT("Select a compatible active target.");
    return true;
}
}

bool UOGGameCoreSubsystem::ReadRulerTurnCommands(const FOGEntityId& Participant, const FOGEntityId& Focus,
    TArray<FOGRulerTurnCommandView>& Out, FString& Error) const
{
    Out.Reset();
    Error.Reset();
    const auto* Battle = GetOwnedLuminousTurnBattle();
    const auto* Session = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!IsCoreReady() || !WorldStore || !Battle || !Session || !Session->IsBoundToStoredRuler() ||
        Session->BoundRulerId != ActiveCombatRulerId) return false;
    const auto& State = Battle->GetState();
    if (State.Status != EOGTurnBattleStatus::Running || State.ExecutionMode != EOGCombatExecutionMode::Turn) return true;
    if (State.RulerCommandSlots.IsEmpty()) return true;

    const auto* Source = State.Units.FindByPredicate([&](const auto& Unit) { return Unit.UnitEntityId == Participant; });
    bool bOwned = false;
    if (!Source || !TryIsPlayerBattleParticipant(Participant, bOwned, Error) || !bOwned) return false;
    const int32 Acting = Battle->SelectNextActingUnitIndex();
    const bool bOwnDecision = State.Units.IsValidIndex(Acting) && State.Units[Acting].TeamIndex == Source->TeamIndex;
    for (const FOGContentId& Id : State.RulerCommandSlots)
    {
        const auto* Command = FindCommand(Id);
        if (!Command || !Command->ValidateDefinition(Error)) continue;
        auto& View = Out.AddDefaulted_GetRef();
        if (!ReadCommand(*WorldStore, State, ActiveCombatRulerId, Source->TeamIndex, *Command, Focus,
            GetCanonicalWorldTick(), View, Error)) return false;
        if (View.bAvailable && ((Command->bRequireAlliedDecision && !bOwnDecision) || IsNativeTurnInspectionPaused()))
        {
            View.bAvailable = false;
            View.Reason = TEXT("Available at your team's next decision.");
        }
    }
    Error.Reset();
    return true;
}

bool UOGGameCoreSubsystem::SubmitRulerTurnCommand(const FOGEntityId& Participant, const FOGEntityId& Focus,
    const FOGContentId& Id, FString& Error)
{
    Error.Reset();
    const auto* Battle = GetOwnedLuminousTurnBattle();
    if (!IsInGameThread() || !IsCoreReady() || bReleasingCanonicalRuntime || bSubmittingNativeAction ||
        !Battle || !WorldStore || WorldStore->IsWriteTransactionActive() || bNativeRecoveryAwaitingWorld ||
        HasStagedTurnMotion(Battle->GetState()) || !Battle->GetPendingTriggeredActions().IsEmpty())
    {
        Error = TEXT("Wait for the current battle action to settle.");
        return false;
    }
    TGuardValue<bool> Submitting(bSubmittingNativeAction, true);
    if (!WorldStore->BeginTransaction(Error)) return false;
    const auto Rollback = [&]() { FString Ignored; WorldStore->RollbackTransaction(Ignored); return false; };

    TArray<FOGRulerTurnCommandView> Views;
    if (!ReadRulerTurnCommands(Participant, Focus, Views, Error)) return Rollback();
    const auto* Offer = Views.FindByPredicate([&](const auto& View) { return View.Id == Id; });
    const auto* Command = FindCommand(Id);
    if (!Offer || !Offer->bAvailable || !Command)
    {
        Error = Offer && !Offer->Reason.IsEmpty() ? Offer->Reason : TEXT("This Ruler Command is unavailable.");
        return Rollback();
    }

    FOGTurnBattle Candidate = *Battle;
    if (!Candidate.ApplyRulerTimelineCommand(ActiveCombatRulerId, *Command, Offer->Targets, Error)) return Rollback();
    if (Command->ResourceAmount > 0)
    {
        bool bFound = false;
        int64 Balance = 0;
        if (!WorldStore->TryReadResourceBalance(ActiveCombatRulerId, Command->CostsResource, bFound, Balance, Error) ||
            !bFound || Balance < Command->ResourceAmount ||
            !WorldStore->SetResourceBalance(ActiveCombatRulerId, Command->CostsResource, Balance - Command->ResourceAmount, Error))
            return Rollback();
    }

    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId();
    Event.EventType = TEXT("combat.ruler_command");
    Event.WorldTick = GetCanonicalWorldTick();
    Event.PrimaryEntity = ActiveCombatRulerId;
    Event.RelatedEntities = Offer->Targets;
    Event.RelatedEntities.AddUnique(Candidate.GetState().BattleId);
    Event.bChronicleEligible = true;
    auto Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("battle_id"), Candidate.GetState().BattleId.ToString());
    Payload->SetStringField(TEXT("command_id"), Id.ToString());
    Payload->SetStringField(TEXT("resource_id"), Command->CostsResource.ToString());
    Payload->SetStringField(TEXT("resource_cost"), LexToString(Command->ResourceAmount));
    if (!FJsonSerializer::Serialize(Payload, TJsonWriterFactory<>::Create(&Event.PayloadJson)) ||
        !WorldStore->AppendWorldEvent(Event, Error) ||
        !PersistNativeEncounter(Candidate, ActiveCombatRulerId, Event, nullptr, false, Error) ||
        !WorldStore->CommitTransaction(Error)) return Rollback();

    *OwnedLuminousTurnBattle = MoveTemp(Candidate);
    LastNativeBattleReceipt = Event.EventId;
    SetPlayerTurnAutoEnabled(false);
    const auto State = OwnedLuminousTurnBattle->GetState();
    OnNativeBattleStateCommitted.Broadcast(State, Event.EventId);
    return true;
}
