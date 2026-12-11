#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGEarnedKitBoundaryPreparation.h"
#include "Combat/OGNativeBattlefieldSubsystem.h"

#include "Combat/OGRulerTurnCommand.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "EngineUtils.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Progression/OGCharacterDevelopmentService.h"
#include "Progression/OGRankService.h"
#include "Runtime/OGFoundationCharacterRuntime.h"
#include "Serialization/JsonReader.h"
#include "World/OGOwnedEquipmentService.h"
#include "World/OGStartingRegionPresentation.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGDomainPowerExecution.h"
#include "World/OGFactionWarService.h"

namespace
{
const UOGRulerTurnCommand* FindCommand(const FOGContentId& Id)
{
    const auto* Library = UOGDefinitionLibrary::Get();
    return Library ? Cast<UOGRulerTurnCommand>(Library->Resolve(UOGRulerTurnCommand::SystemId(), Id)) : nullptr;
}

bool ReadCommand(IOGWorldStore& Store, const FOGTurnBattleState& State, const FOGEntityId& Ruler,
    int32 Team, const UOGRulerTurnCommand& Definition, const FOGEntityId& Focus, int64 Tick,
    FOGRulerTurnCommandView& Out, FString& Error, FOGOptionalPackageHost* Host)
{
    Out.Id = Definition.DefinitionId;
    Out.Name = Definition.DisplayName.ToString();
    int32 NextUses=0; int64 NextReadyAt=0;
    if (!Definition.TryReadClockAdmission(State,NextUses,NextReadyAt,Out.Reason)) return true;

    bool bKnown = false;
    if (!Definition.IsKnownTo(Store,Ruler,Tick,bKnown,Error)) return false;
    if (!bKnown)
    {
        Out.Reason = TEXT("The Ruler needs the required skill state.");
        return true;
    }

    bool bDomainAllowed=false; FOGEntityId DomainCore;
    if (!FOGDomainPowerExecution::ReadCommandAuthority(Store,Ruler,Definition,Tick,
        bDomainAllowed,DomainCore,Error,Host)) return false;
    if (!bDomainAllowed)
    {
        Out.Reason=TEXT("The command requires an active Domain power at the Ruler's actual location.");
        return true;
    }

    if (Definition.RequiredSecuredLocation.IsValid())
    {
        bool bControls = false;
        if (!FOGTerritoryControlService(Store).HasSecuredControlAtLocation(
            Definition.RequiredSecuredLocation, Ruler, FOGEntityId(), Tick, bControls, Error)) return false;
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
        if (!Store.TryReadResourceBalance(Ruler, Definition.CostsResource, bFound, Balance, Error, Tick)) return false;
        if (!bFound || Balance < Definition.ResourceAmount)
        {
            Out.Reason = TEXT("The command's resource cost is unavailable.");
            return true;
        }
    }

    const bool bReserve = Definition.Targets == EOGRulerTurnCommandTargets::SelectedReserveAlly;
    const bool bAlly = bReserve || Definition.Targets == EOGRulerTurnCommandTargets::SelectedAlly ||
        Definition.Targets == EOGRulerTurnCommandTargets::ActiveAllies;
    const bool bArea = Definition.Targets == EOGRulerTurnCommandTargets::ActiveAllies ||
        Definition.Targets == EOGRulerTurnCommandTargets::ActiveOpponents;
    for (const auto& Unit : State.Units)
    {
        const bool bPresent = bReserve ? Unit.IsAlive() && Unit.Presence == EOGCombatPresence::Reserve : Unit.IsLivingFieldTarget();
        if (!bPresent || (Unit.TeamIndex == Team) != bAlly || (!bArea && Unit.UnitEntityId != Focus)) continue;
        if (Definition.Effect == EOGRulerTurnCommandEffect::RestoreHealth &&
            FOGLargeNumber::Compare(Unit.CurrentHp, Unit.Stats.MaxHp) >= 0) continue;
        Out.Targets.Add(Unit.UnitEntityId);
    }
    Out.bAvailable = !Out.Targets.IsEmpty();
    if (!Out.bAvailable)
    {
        if (Definition.Effect == EOGRulerTurnCommandEffect::RestoreHealth)
            Out.Reason = TEXT("Select an eligible character needing restoration.");
        else if (bReserve) Out.Reason = TEXT("Select a living reserve.");
        else Out.Reason = bArea ? TEXT("No eligible field participants.") : TEXT("Select a compatible active target.");
    }
    return true;
}
}

bool UOGGameCoreSubsystem::ReadRulerTurnCommands(const FOGEntityId& Participant, const FOGEntityId& Focus,
    TArray<FOGRulerTurnCommandView>& Out, FString& Error) const
{
    const auto* Battle=GetOwnedLuminousTurnBattle();
    if (!Battle) { Out.Reset(); Error=TEXT("No current encounter."); return false; }
    return ReadRulerTurnCommandsFor(*Battle,Participant,Focus,Out,Error);
}

bool UOGGameCoreSubsystem::ReadRulerTurnCommandsFor(const FOGTurnBattle& Battle,
    const FOGEntityId& Participant,const FOGEntityId& Focus,
    TArray<FOGRulerTurnCommandView>& Out,FString& Error) const
{
    Out.Reset();
    Error.Reset();
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsCoreReady() || !WorldStore || !Session || !Session->IsBoundToStoredRuler() ||
        Session->BoundRulerId!=ActiveCombatRulerId) return false;
    const auto& State=Battle.GetState();
    if (State.Status != EOGTurnBattleStatus::Running || State.ExecutionMode != EOGCombatExecutionMode::Turn) return true;
    if (State.RulerCommandSlots.IsEmpty()) return true;

    const auto* Source = State.Units.FindByPredicate([&](const auto& Unit) { return Unit.UnitEntityId == Participant; });
    bool bOwned = false;
    if (!Source || !TryIsPlayerBattleParticipant(Participant, bOwned, Error) || !bOwned) return false;
    const int32 Acting = Battle.SelectNextActingUnitIndex();
    const bool bOwnDecision = State.Units.IsValidIndex(Acting) && State.Units[Acting].TeamIndex == Source->TeamIndex;
    for (const FOGContentId& Id : State.RulerCommandSlots)
    {
        const auto* Command = FindCommand(Id);
        if (!Command || !Command->ValidateDefinition(Error)) continue;
        auto& View = Out.AddDefaulted_GetRef();
        if (!ReadCommand(*WorldStore, State, ActiveCombatRulerId, Source->TeamIndex, *Command, Focus,
            GetCanonicalWorldTick(), View, Error, GetOptionalPackageHost())) return false;
        if (View.bAvailable && Command->Effect == EOGRulerTurnCommandEffect::DeployReserve &&
            !UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(), State.BattleId, View.Targets[0]))
        {
            View.bAvailable = false;
            View.Reason = TEXT("The reserve's physical participant is still reconnecting.");
        }
        if (View.bAvailable && ((Command->bRequireAlliedDecision && !bOwnDecision) || IsNativeTurnInspectionPaused()))
        {
            View.bAvailable = false;
            View.Reason = TEXT("Available at your team's next decision.");
        }
    }
    Error.Reset();
    return true;
}

bool UOGGameCoreSubsystem::IsRulerTurnCommandStaged() const
{
    const auto* Contact = StagedRulerCommand.Get();
    const auto* Battle = GetOwnedLuminousTurnBattle();
    return Contact && Battle && Contact->IsRulerCommandStagedFor(Battle->GetState().BattleId);
}

bool UOGGameCoreSubsystem::ReadRulerFieldSource(AActor*& OutBody, FOGCombatUnitState& Out, FString& Error) const
{
    OutBody = nullptr;
    Out = FOGCombatUnitState();
    const auto* Battle = GetOwnedLuminousTurnBattle();
    if (!Battle || !GetWorld() || !WorldStore || !ActiveCombatRulerId.IsValid()) return false;
    FOGFoundationCharacterProjection Projection;
    for (TActorIterator<AOGWorldPrototypeCharacter> It(GetWorld()); It; ++It)
    {
        auto* Actor = *It;
        const auto* Body = IsValid(Actor) ? Actor->FindComponentByClass<UOGInteractionParticipantComponent>() : nullptr;
        if (!Body || Body->GetBoundCanonicalEntityId() != ActiveCombatRulerId || Actor->IsActorBeingDestroyed() ||
            !UOGCanonicalCombatActorBindingComponent::HasNativeSkeletalBody(*Actor)) continue;
        if (OutBody)
        {
            Error = TEXT("The Ruler Command requires one unambiguous original source body.");
            return false;
        }
        if (!Body->GetCurrentProjection(Projection, Error) || Projection.Context.EntityId != ActiveCombatRulerId)
            return false;
        OutBody = Actor;
    }
    if (!OutBody)
    {
        Error = TEXT("The original Ruler body is unavailable.");
        return false;
    }

    if (const auto* Existing = Battle->GetState().Units.FindByPredicate(
        [&](const auto& Unit) { return Unit.UnitEntityId == ActiveCombatRulerId; }))
    {
        Out = *Existing;
        Out.Stats = Battle->GetNativeEffectiveStats(ActiveCombatRulerId);
    }
    else
    {
        const auto* Library = UOGDefinitionLibrary::Get();
        const auto* Encounter = Library ? Cast<UOGNativeEncounterDefinition>(
            Library->Resolve(TEXT("encounter"), Battle->GetState().EncounterDefinitionId)) : nullptr;
        TSharedPtr<FJsonObject> Saved;
        FString Identity, Version;
        if (!Encounter || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Projection.EntityStateJson), Saved) || !Saved ||
            !Saved->TryGetStringField(Encounter->CanonicalIdentityField.ToString(), Identity) ||
            !Saved->TryGetStringField(Encounter->CanonicalVersionField.ToString(), Version))
        {
            Error = TEXT("The Ruler's original combat identity and Version are unavailable.");
            return false;
        }
        Out.UnitEntityId = ActiveCombatRulerId;
        Out.IdentityId = FOGContentId(MoveTemp(Identity));
        const auto* Kit = UOGCharacterGameplayDefinition::Find(Out.IdentityId, FOGContentId(MoveTemp(Version)), Error);
        if (!Kit) return false;
        Out.SkillSet = Kit->Skills;
        Out.Stats = Kit->EncounterBaseStats;
        Out.CurrentHp = Out.Stats.MaxHp;
        bool bRanked = false;
        if (!FOGRankService(*WorldStore).ResolveEffectiveRank(Out.UnitEntityId, bRanked, Out.RankProjection, Error) ||
            !FOGOwnedEquipmentService(*WorldStore).ProjectCombatUnit(Out, Error) ||
            !FOGCharacterDevelopmentService(*WorldStore).ProjectCombatUnit(Out, Error, TOptional<int64>(GetCanonicalWorldTick())) ||
            !FOGCombatVitalityService(*WorldStore).Project(Out, Error)) return false;
        if (!FOGDomainPowerExecution::ProjectExternalCombatSource(*WorldStore,*Battle,Out,
            GetCanonicalWorldTick(),GetOptionalPackageHost(),Error)) return false;
    }
    if (!Out.IsAlive() || Out.Presence == EOGCombatPresence::Removed)
    {
        Error = TEXT("The Ruler's current body cannot perform this command.");
        return false;
    }
    return true;
}

bool UOGGameCoreSubsystem::SubmitRulerTurnCommand(const FOGEntityId& Participant, const FOGEntityId& Focus,
    const FOGContentId& Id, FString& Error)
{
    const auto* Command = FindCommand(Id);
    if (!Command || Command->Effect != EOGRulerTurnCommandEffect::FieldAttack)
        return CommitRulerTurnCommand(Participant, Focus, Id, nullptr, nullptr, Error);

    Error.Reset();
    const auto* Battle = GetOwnedLuminousTurnBattle();
    if (!IsInGameThread() || !IsCoreReady() || bReleasingCanonicalRuntime || bSubmittingNativeAction ||
        !Battle || !WorldStore || WorldStore->IsWriteTransactionActive() || bNativeRecoveryAwaitingWorld ||
        HasStagedTurnMotion(Battle->GetState()) || !Battle->GetPendingTriggeredActions().IsEmpty())
    {
        Error = TEXT("Wait for the current battle action to settle.");
        return false;
    }
    const auto OriginalBattle=Battle->GetState().BattleId;
    if (!SynchronizeOwnedEarnedKits(Error)) return false;
    Battle=GetOwnedLuminousTurnBattle();
    Command=FindCommand(Id);
    if (!IsCoreReady() || bReleasingCanonicalRuntime || bSubmittingNativeAction ||
        !Battle || Battle->GetState().BattleId!=OriginalBattle ||
        Battle->GetState().Status!=EOGTurnBattleStatus::Running ||
        Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::Turn ||
        !Command || Command->Effect!=EOGRulerTurnCommandEffect::FieldAttack ||
        HasStagedTurnMotion(Battle->GetState()) || !Battle->GetPendingTriggeredActions().IsEmpty())
    {
        Error=TEXT("The Ruler decision changed while its earned skills were synchronized.");
        return false;
    }
    TArray<FOGRulerTurnCommandView> Views;
    if (!ReadRulerTurnCommands(Participant, Focus, Views, Error)) return false;
    const auto* Offer = Views.FindByPredicate([&](const auto& View) { return View.Id == Id; });
    if (!Offer || !Offer->bAvailable)
    {
        Error = Offer && !Offer->Reason.IsEmpty() ? Offer->Reason : TEXT("This Ruler Command is unavailable.");
        return false;
    }

    AActor* Body = nullptr;
    FOGCombatUnitState Source;
    if (!ReadRulerFieldSource(Body, Source, Error)) return false;
    for (const auto& Target : Offer->Targets)
        if (!UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(), Battle->GetState().BattleId, Target))
        {
            Error = TEXT("The target's actual World body is still reconnecting.");
            return false;
        }

    auto* Contact = Body->FindComponentByClass<UOGTurnContactActionComponent>();
    if (!Contact)
    {
        Contact = NewObject<UOGTurnContactActionComponent>(Body);
        Body->AddInstanceComponent(Contact);
        Contact->RegisterComponent();
    }
    FOGResolvedCombatAction Action;
    Action.ActionId = FOGEntityId::NewId();
    Action.SourceUnitId = ActiveCombatRulerId;
    Action.SkillId = Id;
    Action.TargetUnitIds = Offer->Targets;
    StagedRulerCommand = Contact;
    const auto* Library = UOGDefinitionLibrary::Get();
    StagedRulerDefinitionRevision = Library ? Library->GetRevision() : -1;
    if (!Contact->StageRulerTurnCommand(*this, Battle->GetState().BattleId, Action, Command->SourceMotion,
        Participant, Focus, Error))
    {
        StagedRulerCommand.Reset();
        return false;
    }
    SetPlayerTurnAutoEnabled(false);
    return true;
}

bool UOGGameCoreSubsystem::CommitRulerTurnCommand(const FOGEntityId& Participant, const FOGEntityId& Focus,
    const FOGContentId& Id, const UOGTurnContactActionComponent* Contact, const FOGResolvedCombatAction* Proof, FString& Error)
{
    Error.Reset();
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    const auto* Battle = GetOwnedLuminousTurnBattle();
    if (!IsInGameThread() || !IsCoreReady() || bReleasingCanonicalRuntime || bSubmittingNativeAction ||
        !Battle || !WorldStore || WorldStore->IsWriteTransactionActive() || bNativeRecoveryAwaitingWorld ||
        (!Contact && HasStagedTurnMotion(Battle->GetState())) || !Battle->GetPendingTriggeredActions().IsEmpty())
    {
        Error = TEXT("Wait for the current battle action to settle.");
        return false;
    }
    if (Contact && (!Proof || StagedRulerCommand.Get() != Contact || !IsRulerTurnCommandStaged() ||
        Proof->ActionId != Contact->GetPendingActionReceipt() || CommittedNativeActionIds.Contains(Proof->ActionId) ||
        Proof->SourceUnitId != ActiveCombatRulerId || Proof->SkillId != Id ||
        !UOGDefinitionLibrary::Get() || UOGDefinitionLibrary::Get()->GetRevision() != StagedRulerDefinitionRevision))
    {
        Error = TEXT("The hostile command requires its exact original contact and current source.");
        return false;
    }
    TGuardValue<bool> Submitting(bSubmittingNativeAction, true);
    const auto Encounter=Battle->GetState().BattleId;
    if (!ObserveOwnedNativeFields(Error)) return false;
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    Battle=GetOwnedLuminousTurnBattle();
    if (!Battle || Battle->GetState().BattleId!=Encounter || Battle->GetState().Status!=EOGTurnBattleStatus::Running ||
        Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::Turn ||
        (Contact && (!IsValid(Contact) || StagedRulerCommand.Get()!=Contact || !IsRulerTurnCommandStaged())))
    { Error=TEXT("Actual field consequences ended the original Ruler Command decision."); return false; }
    FOGTurnBattle Candidate=*Battle;
    FOGPreparedEarnedKitBoundary EarnedKits;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> EarnedConsumers;
    if (!PrepareOwnedEarnedKits(Candidate,EarnedKits,EarnedConsumers,Error)) return false;
    const bool bEarnedKitsChanged=Candidate.GetNativeAbilityRevision()!=Battle->GetNativeAbilityRevision();
    FOGNativeBattlefieldTransaction NativeFields;
    if (!NativeFields.Begin(*this,Candidate,Error)) return false;
    if (!WorldStore->BeginTransaction(Error)) return false;
    const auto Rollback = [&]() { FString Ignored; WorldStore->RollbackTransaction(Ignored); return false; };

    if (!FOGEarnedKitBoundaryPreparation::ValidateTransaction(*WorldStore,*Battle,
        LastNativeBattleReceipt,GetCanonicalWorldTick(),EarnedKits,Error)) return Rollback();
    if (!ReconcileOwnedActionBaseline(Candidate,Error)) return Rollback();
    TArray<FOGRulerTurnCommandView> Views;
    if (!ReadRulerTurnCommandsFor(Candidate,Participant,Focus,Views,Error)) return Rollback();
    const auto* Offer = Views.FindByPredicate([&](const auto& View) { return View.Id == Id; });
    const auto* Command = FindCommand(Id);
    if (!Offer || !Offer->bAvailable || !Command)
    {
        Error = Offer && !Offer->Reason.IsEmpty() ? Offer->Reason : TEXT("This Ruler Command is unavailable.");
        return Rollback();
    }

    const auto Before=Candidate.GetState();
    const bool bField = Command->Effect == EOGRulerTurnCommandEffect::FieldAttack;
    if (bField != (Contact != nullptr) || (Proof && Proof->TargetUnitIds != Offer->Targets))
    {
        Error = TEXT("The Ruler Command targets or contact no longer match the staged action.");
        return Rollback();
    }
    FOGCombatUnitState Source;
    if (bField)
    {
        AActor* Body = nullptr;
        if (!ReadRulerFieldSource(Body, Source, Error) || Body != Contact->GetOwner()) return Rollback();
        if (Candidate.GetState().Units.ContainsByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Source.UnitEntityId;}))
            Source.Stats=Candidate.GetNativeEffectiveStats(Source.UnitEntityId);
        for (const auto& Target : Offer->Targets)
            if (!UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(), Before.BattleId, Target))
            {
                Error = TEXT("The field target is no longer embodied.");
                return Rollback();
            }
    }
    {
        TGuardValue<bool> Evaluation(bEvaluatingCanonicalCombatTransaction,true);
        TMap<FString,int32> Activations;
        TGuardValue<TMap<FString,int32>*> Budget(Candidate.NativeRootActivationBudget,&Activations);
        Candidate.LastNativeReactions.Reset();
        if (!SettleNativeCombatFieldObservations(Candidate,Error)) return Rollback();
        auto ObservedReactions=MoveTemp(Candidate.LastNativeReactions); Candidate.LastNativeReactions.Reset();
        if (!Candidate.ApplyRulerCommand(ActiveCombatRulerId, *Command, Offer->Targets, bField ? &Source : nullptr, Error) ||
            !SettleNativeCombatFieldObservations(Candidate,Error))
            return Rollback();
        ObservedReactions.Append(MoveTemp(Candidate.LastNativeReactions)); Candidate.LastNativeReactions=MoveTemp(ObservedReactions);
    }
    if (!NativeFields.Prepare(Candidate,Error)) return Rollback();
    const int64 ActionWorldTick = GetCanonicalWorldTick();
    if (Command->ResourceAmount > 0)
    {
        bool bFound = false;
        int64 Balance = 0;
        if (!WorldStore->TryReadResourceBalance(ActiveCombatRulerId, Command->CostsResource, bFound, Balance, Error, ActionWorldTick) ||
            !bFound || Balance < Command->ResourceAmount ||
            !WorldStore->SetResourceBalance(ActiveCombatRulerId, Command->CostsResource, Balance - Command->ResourceAmount, Error, ActionWorldTick))
            return Rollback();
    }

    FOGResolvedCombatAction Action;
    Action.ActionId = Proof ? Proof->ActionId : FOGEntityId::NewId();
    Action.SourceUnitId = ActiveCombatRulerId;
    Action.SkillId = Id;
    Action.TargetUnitIds = Offer->Targets;
    if (!FOGDomainPowerExecution::ConsumeCommandAuthority(*WorldStore,ActiveCombatRulerId,*Command,
        Focus,Action.ActionId,ActionWorldTick,Error,GetOptionalPackageHost())) return Rollback();
    auto Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("resource_id"), Command->CostsResource.ToString());
    Payload->SetStringField(TEXT("resource_cost"), LexToString(Command->ResourceAmount));
    if (Command->bRequiresDomainAuthority)
        Payload->SetStringField(TEXT("domain_use_operation_id"),Command->DomainUseOperationId.ToString());
    FOGWorldEvent Event;
    FOGNativeBattleOutcome Outcome;
    const auto& After = Candidate.GetState();
    if (!FJsonSerializer::Serialize(Payload, TJsonWriterFactory<>::Create(&Action.ResolutionJson)) ||
        !FOGCombatActionJournal::BuildRulerCommandEvent(Before, After, Action, Candidate.GetLastNativeReactions(),
            ActiveCombatRulerId, ActionWorldTick, Event, Error) ||
        !AttachCanonicalCombatEvidence(Candidate,Battle->GetLog().GetNextSequence(),Event,Error) ||
        !AttachEarnedKitAdmissionEvidence(EarnedKits,Event,Error) ||
        !WorldStore->AppendWorldEvent(Event, Error) ||
        !FOGFactionWarService(*WorldStore).ObservePhysicalCombatReceipt(Event.EventId,ActionWorldTick,Error) ||
        !FOGCombatVitalityService(*WorldStore).Commit(Before, After, ActiveCombatRulerId, Event, Error) ||
        (After.Status == EOGTurnBattleStatus::Completed &&
            !FOGCombatRewardService(*WorldStore).ApplyCommittedVictory(After, ActiveCombatRulerId, Event, Outcome, Error)) ||
        !PersistNativeEncounter(Candidate, ActiveCombatRulerId, Event, &Action, false, Error,
            bEarnedKitsChanged?&EarnedConsumers:nullptr) ||
        !WorldStore->CommitTransaction(Error)) return Rollback();

    *OwnedLuminousTurnBattle = MoveTemp(Candidate);
    if (bEarnedKitsChanged) ActiveEncounterDefinitionConsumers=MoveTemp(EarnedConsumers);
    LastNativeBattleOutcome = MoveTemp(Outcome);
    LastNativeBattleReceipt = Event.EventId;
    const auto State = OwnedLuminousTurnBattle->GetState();
    const auto Reactions = OwnedLuminousTurnBattle->GetLastNativeReactions();
    SetCommittedNativeCombatProvenance(Event,State,&Action);
    SetPlayerTurnAutoEnabled(false);
    CommittedNativeActionIds.Add(Action.ActionId);
    for (const auto& Reaction : Reactions)
        if (Reaction.bExecuted) CommittedNativeActionIds.Add(Reaction.Action.ActionId);
    if (!LastNativeBattleOutcome.RewardEventIds.IsEmpty())
        if (auto* Session = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
            Session && Session->BoundRulerId == ActiveCombatRulerId)
        {
            FString Warning;
            if (!Session->RefreshCanonicalProjections(Warning))
                UE_LOG(LogTemp, Warning, TEXT("Ruler Command rewards saved; roster refresh failed: %s"), *Warning);
        }
    TArray<FOGResolvedCombatAction> Notifications; Notifications.Add(Action);
    for (const auto& Reaction : Reactions)
        if (Reaction.bExecuted) Notifications.Add(Reaction.Action);
    QueueNativeCombatPublication(Event,MoveTemp(Notifications),&NativeFields);
    return true;
}
