#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Combat/OGWorldPartyExecution.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGCharacterWorldStateService.h"
#include "Content/OGDefinitionLibrary.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"

bool UOGGameCoreSubsystem::ConfigureOwnedWorldParty(const TArray<FOGEntityId>& Members,
    const FOGEntityId& Controlled,FString& Error)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime ||
        !WorldStore || !OwnedLuminousTurnBattle || bNativeRecoveryAwaitingWorld)
    { Error=TEXT("The immediate World party has no settled canonical encounter."); return false; }
    auto* Player=GetWorld()?UGameplayStatics::GetPlayerController(GetWorld(),0):nullptr;
    const auto* Body=Player?Player->GetPawn():nullptr;
    const auto BattleId=OwnedLuminousTurnBattle->GetState().BattleId;
    if (!Body || !Player->IsLocalController() ||
        UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BattleId,Controlled)!=Body)
    { Error=TEXT("Party admission must retain the actually controlled canonical body."); return false; }
    for (const auto& Id:Members)
    {
        bool Allowed=Id==ActiveCombatRulerId;
        if (!Allowed && !FOGCharacterWorldStateService(*WorldStore).CanCommandIndividual(
            ActiveCombatRulerId,Id,GetCanonicalWorldTick(),NAME_None,Allowed,Error)) return false;
        if (!Allowed || !UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BattleId,Id))
        { Error=TEXT("An immediate party member lacks actual ownership/command or its independent native body."); return false; }
    }
    FOGContentId Continuation;
    if (const auto* Library=UOGDefinitionLibrary::Get())
        if (const auto* Definition=Cast<UOGNativeEncounterDefinition>(Library->Resolve(
            TEXT("encounter"),OwnedLuminousTurnBattle->GetState().EncounterDefinitionId)))
            Continuation=Definition->WorldRulerDefeatContinuationEffect;
    TGuardValue<bool> Guard(bSubmittingNativeAction,true);
    return ExecuteWorldCombatMutation(TEXT("combat.world_party_configured"),nullptr,INDEX_NONE,false,
        [&](FOGTurnBattle& Candidate,FString& E)
        { return Candidate.ConfigureWorldParty(ActiveCombatRulerId,Members,Controlled,Continuation,E); },Error);
}

bool UOGGameCoreSubsystem::SwitchOwnedWorldParty(const FOGEntityId& Target,FString& Error)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!AdvanceOwnedWorldCombatTime(Error)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime ||
        !WorldStore || !OwnedLuminousTurnBattle || bNativeRecoveryAwaitingWorld)
    { Error=TEXT("World switching requires its settled native encounter."); return false; }
    const auto State=OwnedLuminousTurnBattle->GetState();
    auto* Player=GetWorld()?UGameplayStatics::GetPlayerController(GetWorld(),0):nullptr;
    auto* Source=Player?Player->GetPawn():nullptr;
    auto* Incoming=Cast<APawn>(UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),State.BattleId,Target));
    if (!Player || !Player->IsLocalController() || !Source || !Incoming ||
        UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),State.BattleId,State.WorldPartyControlledId)!=Source)
    { Error=TEXT("World switching requires both real bodies and the current local controller."); return false; }
    const auto* Commitment=Source->FindComponentByClass<UOGWorldActionRuntimeComponent>();
    if (Commitment && !Commitment->CanCancelTo(EOGActionCancelDestination::Switch))
    { Error=TEXT("The current skill has no authored switch cancel window."); return false; }
    bool Allowed=Target==ActiveCombatRulerId;
    if (!Allowed && !FOGCharacterWorldStateService(*WorldStore).CanCommandIndividual(
        ActiveCombatRulerId,Target,GetCanonicalWorldTick(),NAME_None,Allowed,Error)) return false;
    if (!Allowed) { Error=TEXT("The selected member is no longer commandable."); return false; }
    TGuardValue<bool> Guard(bSubmittingNativeAction,true);
    return ExecuteWorldCombatMutation(TEXT("combat.world_party_switched"),nullptr,INDEX_NONE,false,
        [&](FOGTurnBattle& Candidate,FString& E){return Candidate.SwitchWorldParty(Target,E);},Error);
}


bool UOGGameCoreSubsystem::CommitWorldPartyPresenceTransfer(const FOGTurnBattleState& Before,
    const FOGTurnBattleState& After,FString& Error)
{
    if (After.ExecutionMode!=EOGCombatExecutionMode::World || After.WorldPartyMembers.IsEmpty() ||
        Before.WorldPartyControlledId==After.WorldPartyControlledId) return true;
    if (!WorldStore || !WorldStore->IsWriteTransactionActive())
    { Error=TEXT("Party presence transfer requires its canonical combat transaction."); return false; }
    const auto SourceId=Before.WorldPartyControlledId.IsValid()?Before.WorldPartyControlledId:After.WorldPartyControlledId;
    if (!SourceId.IsValid()) return true;
    auto* Source=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),After.BattleId,SourceId);
    auto* Incoming=After.WorldPartyControlledId.IsValid()?UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
        GetWorld(),After.BattleId,After.WorldPartyControlledId):nullptr;
    if (!Source || (After.WorldPartyControlledId.IsValid() && !Incoming) || Source->GetActorLocation().ContainsNaN())
    { Error=TEXT("Party control cannot retain a position without its actual canonical bodies."); return false; }
    bool Found=false; FOGWorldPresenceRecord Presence;
    if (!WorldStore->TryReadWorldPresence(SourceId,Found,Presence,Error) || !Found)
    { if (Error.IsEmpty()) Error=TEXT("The outgoing party body has no canonical World presence."); return false; }
    UOGWorldSimulationLocationComponent* Frame=nullptr;
    if (!UOGWorldSimulationReceiver::ResolvePhysicalLocationFrame(*Source,Presence.LocationId,Frame,Error)) return false;
    Presence.LocalPosition=Frame->GetComponentTransform().InverseTransformPosition(Source->GetActorLocation());
    Presence.UpdatedWorldTick=GetCanonicalWorldTick();
    if (Presence.LocalPosition.ContainsNaN() || !WorldStore->UpsertWorldPresence(Presence,Error)) return false;
    if (After.WorldPartyControlledId.IsValid() && After.WorldPartyControlledId!=SourceId)
    {
        Presence.EntityId=After.WorldPartyControlledId;
        if (!WorldStore->UpsertWorldPresence(Presence,Error)) return false;
    }
    return true;
}

bool UOGGameCoreSubsystem::CommitWorldCombatDeparturePresence(const FOGTurnBattleState& Before,
    const FOGTurnBattleState& After,FString& Error)
{
    if (Before.ExecutionMode!=EOGCombatExecutionMode::World || Before.Status!=EOGTurnBattleStatus::Running) return true;
    if (!WorldStore || !WorldStore->IsWriteTransactionActive())
    { Error=TEXT("A physical combat departure requires its canonical action transaction."); return false; }
    for (const auto& Previous:Before.Units)
    {
        // Parked reserves and previously departed/dead rows have no newly
        // exiting physical position to donate to this transaction.
        if (!Previous.IsLivingFieldTarget()) continue;
        const auto* Current=After.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Previous.UnitEntityId;});
        if (After.Status==EOGTurnBattleStatus::Running && Current && Current->IsAlive() &&
            Current->Presence!=EOGCombatPresence::Removed) continue;
        auto* Body=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),Before.BattleId,Previous.UnitEntityId);
        if (!Body || Body->GetActorLocation().ContainsNaN())
        { Error=TEXT("An outgoing physical combatant cannot retain its position without the actual bound body."); return false; }
        bool Found=false; FOGWorldPresenceRecord Presence;
        if (!WorldStore->TryReadWorldPresence(Previous.UnitEntityId,Found,Presence,Error) || !Found)
        { if (Error.IsEmpty()) Error=TEXT("An outgoing combatant has no canonical World presence."); return false; }
        UOGWorldSimulationLocationComponent* Frame=nullptr;
        if (!UOGWorldSimulationReceiver::ResolvePhysicalLocationFrame(*Body,Presence.LocationId,Frame,Error)) return false;
        Presence.LocalPosition=Frame->GetComponentTransform().InverseTransformPosition(Body->GetActorLocation());
        Presence.UpdatedWorldTick=GetCanonicalWorldTick();
        if (Presence.LocalPosition.ContainsNaN() || !WorldStore->UpsertWorldPresence(Presence,Error)) return false;
    }
    return true;
}
