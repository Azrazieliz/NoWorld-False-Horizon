#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGWorldPartyExecution.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Persistence/OGWorldStore.h"
#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const FOGCombatUnitState* CombatParticipant(const FOGTurnBattleState& State,const FOGEntityId& Id)
{
    return (State.Status==EOGTurnBattleStatus::Running || State.Status==EOGTurnBattleStatus::Completed)
        ? State.Units.FindByPredicate([&](const auto& Unit)
            { return Unit.UnitEntityId==Id && Unit.Presence!=EOGCombatPresence::Removed; })
        : nullptr;
}
UOGGameCoreSubsystem* InteractionCore(const FOGInteractionEntry& Entry)
{
    auto* World=Entry.World.Get(); auto* Instance=World?World->GetGameInstance():nullptr;
    return Instance?Instance->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
}
}

bool FOGSystemicInteractionRuntime::HasCombatParticipants(const FOGTurnBattleState& State) const
{
    return Participants.ContainsByPredicate([&](const auto& Participant)
        { return CombatParticipant(State,Participant.Binding.Character.EntityId)!=nullptr; });
}

bool FOGSystemicInteractionRuntime::CaptureCombatHandoffRecovery(const FOGTurnBattleState& State,
    FOGInteractionCombatRecoveryWitness& Out,FString& Error) const
{
    if (!SessionId.IsValid()) { Error=TEXT("A claimed interaction must retain its exact session identity."); return false; }
    Out.SessionIds.AddUnique(SessionId);
    for (const auto& Participant:Participants)
    {
        const auto Id=Participant.Binding.Character.EntityId;
        if (!CombatParticipant(State,Id)) continue;
        const auto* Saved=Restore.FindByPredicate([&](const auto& V){return V.Actor==Participant.Binding.Actor;});
        auto* Actor=Participant.Binding.Actor.Get();
        if (!Saved || !IsValid(Actor) || Actor->IsActorBeingDestroyed() || Actor->GetWorld()!=Entry.World.Get()) continue;
        const auto* Binding=Actor->FindComponentByClass<UOGInteractionParticipantComponent>();
        AActor* CombatBody=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(Entry.World.Get(),State.BattleId,Id);
        if (CombatBody!=Actor && (CombatBody || !Binding || Binding->GetBoundCanonicalEntityId()!=Id)) continue;
        const auto* Party=Actor->GetWorld()->GetSubsystem<UOGWorldPartyExecutionSubsystem>();
        if (Party && Party->OwnsParkedBody(Actor,Id)) continue;
        const auto* Motion=Binding?Binding->GetMotionController():nullptr;
        if (Motion && (Motion->GetActiveCombatReceipt().IsValid() || Motion->GetFinishingCombatReceipt().IsValid())) continue;
        FOGInteractionCombatBodyWitness Body; Body.SessionId=SessionId; Body.ParticipantId=Id; Body.Actor=Actor;
        if (const auto* Character=Cast<ACharacter>(Actor))
            if (const auto* Movement=Character->GetCharacterMovement(); Saved->bOwnsMovementFreeze && Movement &&
                Saved->FrozenMovement.Get()==Movement && Movement->MovementMode==MOVE_None)
            {
                Body.bRestoreMovement=true; Body.MovementMode=Saved->MovementMode;
                Body.CustomMovementMode=Saved->CustomMovementMode;
            }
        if (Saved->bOwnsPrivacyMask && Actor->IsHidden())
        { Body.bRestoreHidden=true; Body.bHidden=Saved->bHidden; }
        if (!Body.bRestoreMovement && !Body.bRestoreHidden) continue;
        if (Out.Bodies.ContainsByPredicate([&](const auto& V){return V.ParticipantId==Id;}))
        { Error=TEXT("Two live interactions cannot own the same participant's native control baseline."); return false; }
        Out.Bodies.Add(MoveTemp(Body));
    }
    return true;
}

bool FOGSystemicInteractionRuntime::ValidateCombatAvailability(const FOGInteractionEntry& Request,FString& Error) const
{
    const auto* Core=InteractionCore(Request);
    if (!Core || !Core->IsCoreReady()) return true;
    if (Core->GetWorldStore()!=&Store)
    { Error=TEXT("Interaction entry requires this world's actual canonical Store."); return false; }
    if (const auto* Party=Request.World->GetSubsystem<UOGWorldPartyExecutionSubsystem>())
        for (const auto& Participant:Request.Participants)
            if (Party->OwnsParkedBody(Participant.Actor.Get(),Participant.Character.EntityId))
            { Error=TEXT("An original interaction body is still owned by the native combat party."); return false; }
    const auto* Battle=Core->GetOwnedLuminousTurnBattle();
    if (!Battle || Battle->GetState().Status!=EOGTurnBattleStatus::Running) return true;
    for (const auto& Participant:Request.Participants)
        if (CombatParticipant(Battle->GetState(),Participant.Character.EntityId))
        {
            Error=TEXT("An original interaction participant is still admitted to the active combat encounter.");
            return false;
        }
    return true;
}

bool FOGSystemicInteractionRuntime::IsHandingOffToCombat() const
{
    if (CombatHandoff.IsSet()) return true;
    if (!bActive) return false;
    const auto* Core=InteractionCore(Entry); const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    return Battle && (Core->IsNativeCombatHandoffPending() || Battle->GetState().Status==EOGTurnBattleStatus::Running) &&
        HasCombatParticipants(Battle->GetState());
}

bool FOGSystemicInteractionRuntime::IsCombatTakeoverBody(const FOGEntityId& Id) const
{
    const auto* Participant=Participants.FindByPredicate([&](const auto& P)
        { return P.Binding.Character.EntityId==Id; });
    if (!Participant) return false;
    if (CombatHandoff.IsSet()) return CombatHandoff->PhysicalBodies.Contains(Participant->Binding.Actor);
    if (!bActive) return false;
    // An explicit exit/source-stop callback may itself commit combat. The
    // current canonical body owner still wins over the older return pose.
    const auto* Core=InteractionCore(Entry); const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle || (!Core->IsNativeCombatHandoffPending() && Battle->GetState().Status!=EOGTurnBattleStatus::Running) ||
        !CombatParticipant(Battle->GetState(),Id)) return false;
    auto* Actor=Participant->Binding.Actor.Get();
    if (!IsValid(Actor) || Actor->IsActorBeingDestroyed() || Actor->GetWorld()!=Entry.World.Get()) return false;
    AActor* Body=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(Entry.World.Get(),Battle->GetState().BattleId,Id);
    const auto* Binding=Actor->FindComponentByClass<UOGInteractionParticipantComponent>();
    return Body==Actor || (!Body && Binding && Binding->GetBoundCanonicalEntityId()==Id);
}

bool FOGSystemicInteractionRuntime::ReconcileCurrentCombat(int64 Tick,bool& HandedOff,FString& Error)
{
    HandedOff=false;
    if (!bActive) return true;
    const auto* Core=InteractionCore(Entry);
    const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle || !HasCombatParticipants(Battle->GetState())) return true;
    if (Core->IsNativeCombatHandoffPending())
    { Error=TEXT("The committed combat publication owns this pending interaction handoff."); return false; }
    if (Battle->GetState().Status!=EOGTurnBattleStatus::Running) return true;
    const int64 CurrentTick=Core->GetCanonicalWorldTick();
    if (CurrentTick<Tick) { Error=TEXT("Interaction handoff cannot outrun the canonical World clock."); return false; }
    const bool Saved=SuspendForCombat(Battle->GetState(),Core->GetLastNativeBattleReceipt(),CurrentTick,Error);
    HandedOff=Saved && !bActive;
    return Saved;
}

bool FOGSystemicInteractionRuntime::SuspendForCombat(const FOGTurnBattleState& State,
    const FOGEntityId& Receipt,int64 Tick,FString& Error,TArray<FOGEntityId>* ReleasedBodyIds)
{
    if (ReleasedBodyIds) ReleasedBodyIds->Reset();
    if ((!bActive && !bCommittingEvent && !bStagingNativePresentation) || !HasCombatParticipants(State)) return true;
    if (!IsInGameThread() || bCommittingEvent || bStagingNativePresentation || CombatHandoff.IsSet() || Store.IsWriteTransactionActive() ||
        !State.BattleId.IsValid() || !Receipt.IsValid() || Tick<0 || Tick<LastWorldTick)
    { Error=TEXT("Combat takeover waits for the current canonical interaction transaction to settle."); return false; }
    if (const auto* Core=InteractionCore(Entry))
    {
        const auto* Current=Core->GetOwnedLuminousTurnBattle();
        if (!Core->IsCoreReady() || Core->GetWorldStore()!=&Store || !Current ||
            Current->GetState().BattleId!=State.BattleId || Current->GetState().Status!=State.Status ||
            Core->GetLastNativeBattleReceipt()!=Receipt || Core->GetCanonicalWorldTick()!=Tick)
        { Error=TEXT("Combat takeover requires the current committed encounter and canonical clock."); return false; }
    }
    FCombatHandoff Handoff; Handoff.State=&State; Handoff.Receipt=Receipt;
    for (const auto& Participant:Participants)
    {
        const auto Id=Participant.Binding.Character.EntityId;
        if (!CombatParticipant(State,Id)) continue;
        Handoff.Participants.Add(Id);
        // Admission owns the canonical participant even while its native body
        // is streamed out or awaiting rebind. Only an actual original body is
        // eligible for physical restoration suppression.
        auto* Actor=Participant.Binding.Actor.Get();
        const auto* Binding=Actor?Actor->FindComponentByClass<UOGInteractionParticipantComponent>():nullptr;
        if (!IsValid(Actor) || Actor->IsActorBeingDestroyed() || Actor->GetWorld()!=Entry.World.Get()) continue;
        AActor* CombatBody=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(Entry.World.Get(),State.BattleId,Id);
        if (CombatBody==Actor || (!CombatBody && Binding && Binding->GetBoundCanonicalEntityId()==Id))
            Handoff.PhysicalBodies.Add(Participant.Binding.Actor);
    }
    TGuardValue<TOptional<FCombatHandoff>> Scope(CombatHandoff,TOptional<FCombatHandoff>(MoveTemp(Handoff)));
    bool Available=true; FString RequirementError;
    const auto* Node=FindNode(CurrentNode);
    // Missing evidence cannot invent a cancellation. A proved authored false
    // requirement uses the existing interrupted frontier, without completion.
    const bool Interrupted=Node && EvaluateActionRequirements(*Node,Tick,Available,RequirementError) && !Available;
    if (Interrupted && !InterruptCurrentAction(TEXT("combat_requirements_changed"),Tick,Error)) return false;
    if (!CommitEvent(TEXT("interaction.suspended"),Interrupted?FName(TEXT("combat_requirements_changed")):
        FName(TEXT("combat_started")),Tick,nullptr,Error)) return false;
    // Successful persistence precedes releasing motion/claims. Failure above
    // retains the same live coordinator for the canonical takeover retry.
    FString Warning; RestoreGameplay(Tick,Warning);
    if (ReleasedBodyIds)
        for (const auto& Participant:Participants)
            if (CombatHandoff->PhysicalBodies.Contains(Participant.Binding.Actor))
                ReleasedBodyIds->AddUnique(Participant.Binding.Character.EntityId);
    if (!Warning.IsEmpty())
    {
        // The suspension is already durable and owns no further playback.
        // A return-placement warning for another role must not block combat's
        // actual participants or cause its committed receipt to be replayed.
        UE_LOG(LogTemp,Warning,TEXT("Interaction suspended for combat; ordinary placement awaits reconciliation: %s"),*Warning);
    }
    return true;
}

bool FOGSystemicInteractionRuntime::AppendCombatHandoffEvidence(FOGWorldEvent& Event,
    const TSharedRef<FJsonObject>& Payload,int64 Tick,FString& Error) const
{
    if (!CombatHandoff.IsSet()) return true;
    const auto& Handoff=CombatHandoff.GetValue();
    if (!Store.IsWriteTransactionActive() || !Handoff.State ||
        (Event.EventType!=TEXT("interaction.suspended") && Event.EventType!=TEXT("interaction.action_interrupted")))
    { Error=TEXT("Combat handoff must retain its own suspended/interrupted interaction receipt."); return false; }
    const auto& State=*Handoff.State;
    const auto* Core=InteractionCore(Entry);
    const FOGTurnBattleState* Current=&State;
    if (Core)
    {
        const auto* Battle=Core->GetOwnedLuminousTurnBattle();
        if (Core->GetWorldStore()!=&Store || !Battle || Core->GetLastNativeBattleReceipt()!=Handoff.Receipt ||
            Battle->GetState().BattleId!=State.BattleId || Battle->GetState().Status!=State.Status)
        { Error=TEXT("The committed combat frontier changed before interaction handoff."); return false; }
        Current=&Battle->GetState();
    }
    bool Found=false; FOGWorldEvent Combat; TSharedPtr<FJsonObject> CombatPayload;
    FString BattleId; double Status=-1;
    if (!Store.TryReadWorldEvent(Handoff.Receipt,Found,Combat,Error) || !Found ||
        Combat.EventId!=Handoff.Receipt || Combat.WorldTick<0 || Combat.WorldTick>Tick ||
        Combat.PrimaryEntity!=(Core?Core->GetOwnedBattleRulerId():RulerId) ||
        !UOGDefinitionLibrary::ValidateUnambiguousJson(Combat.PayloadJson,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Combat.PayloadJson),CombatPayload) || !CombatPayload ||
        !CombatPayload->TryGetStringField(TEXT("battle_id"),BattleId) || BattleId!=State.BattleId.ToString() ||
        !CombatPayload->TryGetNumberField(TEXT("battle_status_after"),Status) ||
        Status!=static_cast<uint8>(State.Status) ||
        (State.Status!=EOGTurnBattleStatus::Running && State.Status!=EOGTurnBattleStatus::Completed))
    { if (Error.IsEmpty()) Error=TEXT("Interaction takeover has no exact committed combat receipt."); return false; }
    auto Evidence=MakeShared<FJsonObject>();
    Evidence->SetStringField(TEXT("battle_id"),State.BattleId.ToString());
    Evidence->SetStringField(TEXT("receipt_id"),Handoff.Receipt.ToString());
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Participant:Participants)
    {
        const auto Id=Participant.Binding.Character.EntityId;
        const auto* Unit=CombatParticipant(*Current,Id);
        if ((Unit!=nullptr)!=Handoff.Participants.Contains(Id))
        { Error=TEXT("Combat takeover changed its exact canonical interaction participants."); return false; }
        if (!Unit) continue;
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("entity_id"),Id.ToString());
        Row->SetNumberField(TEXT("presence"),static_cast<uint8>(Unit->Presence));
        Row->SetBoolField(TEXT("retained_actual_body"),Handoff.PhysicalBodies.Contains(Participant.Binding.Actor));
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    if (Rows.IsEmpty()) { Error=TEXT("An unrelated encounter cannot suspend this interaction."); return false; }
    Evidence->SetArrayField(TEXT("participants"),MoveTemp(Rows));
    Payload->SetObjectField(TEXT("combat_handoff"),Evidence);
    Event.RelatedEntities.AddUnique(State.BattleId);
    if (Event.EventType==TEXT("interaction.action_interrupted"))
    {
        const auto* Node=FindNode(CurrentNode); bool Available=true; TSharedPtr<FJsonObject> Requirements;
        if (!Node || !EvaluateActionRequirements(*Node,Tick,Available,Error,&Requirements) || Available)
        { if (Error.IsEmpty()) Error=TEXT("The interrupted interaction must fail its actual authored requirements."); return false; }
        if (Requirements) Payload->SetObjectField(TEXT("physical_evidence"),Requirements);
    }
    return true;
}
