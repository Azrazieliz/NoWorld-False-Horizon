#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Combat/OGWorldPartyExecution.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "World/OGStrategicRuleExecution.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"

bool UOGNativeEncounterReceiver::CanStartPhysicalAggression(AActor& Interactor,FString& Error) const
{
    const auto* Plan=Cast<UOGNativeEncounterDefinition>(BoundDefinition);
    const auto* Roster=GetOwner()?GetOwner()->FindComponentByClass<UOGWorldEncounterRosterComponent>():nullptr;
    const auto* Source=Interactor.FindComponentByClass<UOGInteractionParticipantComponent>();
    const auto* Target=GetOwner()?GetOwner()->FindComponentByClass<UOGInteractionParticipantComponent>():nullptr;
    auto* Core=GetWorld() && GetWorld()->GetGameInstance()?GetWorld()->GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    if (!IsInGameThread() || FindWorldInteraction(GetOwner(),&Interactor)!=this || !Plan ||
        Plan->Mode!=EOGCombatExecutionMode::World || !Roster || !Roster->bAllowPhysicalAggression ||
        !FMath::IsFinite(Roster->AggressionRangeCentimeters) || Roster->AggressionRangeCentimeters<=0 ||
        !Source || !Target || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive() ||
        !UOGCanonicalCombatActorBindingComponent::HasNativeSkeletalBody(Interactor) ||
        !UOGCanonicalCombatActorBindingComponent::HasNativeSkeletalBody(*GetOwner()))
    { Error=TEXT("Physical engagement requires real canonical bodies and the encounter's authored ingress contract."); return false; }
    FOGFoundationCharacterProjection SourceState,TargetState;
    if (!Source->GetCurrentProjection(SourceState,Error) || !Target->GetCurrentProjection(TargetState,Error)) return false;
    const auto Origin=Interactor.GetActorLocation(),Destination=GetOwner()->GetActorLocation();
    if (Origin.ContainsNaN() || Destination.ContainsNaN() ||
        FVector::DistSquared(Origin,Destination)>FMath::Square(static_cast<double>(Roster->AggressionRangeCentimeters)) ||
        !SourceState.bHasPresence || !TargetState.bHasPresence ||
        SourceState.Presence.LocationId!=TargetState.Presence.LocationId ||
        SourceState.Presence.UpdatedWorldTick>Core->GetCanonicalWorldTick() || TargetState.Presence.UpdatedWorldTick>Core->GetCanonicalWorldTick())
    { Error=TEXT("The selected target is outside the actual authored physical engagement context."); return false; }
    if (Roster->bRequireAggressionLineOfSight)
    {
        FCollisionQueryParams Query(SCENE_QUERY_STAT(NoWorldPhysicalEngagement),true,&Interactor); FHitResult Hit;
        if (GetWorld()->LineTraceSingleByChannel(Hit,Origin,Destination,Roster->AggressionVisibilityChannel,Query) && Hit.GetActor()!=GetOwner())
        { Error=TEXT("The actual environment blocks this physical engagement."); return false; }
    }
    FOGStrategicRuleContext Context; Context.ActorId=SourceState.Context.EntityId;
    Context.SubjectId=Context.TargetId=TargetState.Context.EntityId; Context.LocationId=SourceState.Presence.LocationId;
    Context.WorldTick=Core->GetCanonicalWorldTick(); Context.PackageHost=Core->GetOptionalPackageHost();
    bool Allowed=false;
    if (!FOGStrategicRuleExecution::Evaluate(*Store,Roster->AggressionConditionJson,Context,Allowed,Error)) return false;
    if (!Allowed) { Error=TEXT("This encounter's actual authored engagement conditions are not satisfied."); return false; }
    TArray<FOGResolvedEncounterParticipant> Participants;
    if (!BuildWorldParticipants(Interactor,Participants,Error)) return false;
    const auto* SourceEntry=Participants.FindByPredicate([&](const auto& P){return P.Unit.UnitEntityId==SourceState.Context.EntityId;});
    const auto* TargetEntry=Participants.FindByPredicate([&](const auto& P){return P.Unit.UnitEntityId==TargetState.Context.EntityId;});
    const auto* SourceRole=SourceEntry?Plan->Roles.FindByPredicate([&](const auto& R){return R.Role==SourceEntry->Role;}):nullptr;
    const auto* TargetRole=TargetEntry?Plan->Roles.FindByPredicate([&](const auto& R){return R.Role==TargetEntry->Role;}):nullptr;
    if (!SourceEntry || !TargetEntry || !SourceRole || !TargetRole || SourceRole->TeamIndex==TargetRole->TeamIndex ||
        !SourceEntry->Unit.IsAlive() || !TargetEntry->Unit.IsAlive())
    { Error=TEXT("Physical engagement requires these exact living bodies on opposing authored encounter roles."); return false; }
    return true;
}
UOGNativeEncounterReceiver* UOGNativeEncounterReceiver::FindPhysicalAggressionTarget(AActor* Interactor,AActor* Focus)
{
    auto* Pawn=Cast<APawn>(Interactor);
    if (!Pawn || !Pawn->IsLocallyControlled() || !Pawn->GetWorld()) return nullptr;
    if (Focus)
    {
        auto* Receiver=FindWorldInteraction(Focus,Interactor); FString Error;
        return Receiver && Receiver->CanStartPhysicalAggression(*Interactor,Error)?Receiver:nullptr;
    }
    const auto Forward=Pawn->GetController()?Pawn->GetController()->GetControlRotation().Vector():Pawn->GetActorForwardVector();
    UOGNativeEncounterReceiver* Best=nullptr; double BestFacing=-1,BestDistance=MAX_dbl;
    for (TActorIterator<AActor> It(Pawn->GetWorld());It;++It)
    {
        auto* Receiver=FindWorldInteraction(*It,Interactor); if (!Receiver) continue;
        const auto Direction=It->GetActorLocation()-Pawn->GetActorLocation();
        const double Distance=Direction.SizeSquared(); if (Distance<=UE_DOUBLE_SMALL_NUMBER) continue;
        const double Facing=FVector::DotProduct(Forward.GetSafeNormal(),Direction.GetSafeNormal());
        if (Facing<=0) continue;
        FString Error; if (!Receiver->CanStartPhysicalAggression(*Interactor,Error)) continue;
        if (!Best || Facing>BestFacing || (Facing==BestFacing && Distance<BestDistance))
        { Best=Receiver; BestFacing=Facing; BestDistance=Distance; }
    }
    return Best;
}
bool UOGNativeEncounterReceiver::StartFromPhysicalAction(AActor* Interactor,FName CommandId,int32 ActiveSlot,FString& Error)
{
    if (!Interactor || !CanStartPhysicalAggression(*Interactor,Error)) return false;
    const auto* SourceBody=Interactor->FindComponentByClass<UOGInteractionParticipantComponent>();
    const auto* TargetBody=GetOwner()->FindComponentByClass<UOGInteractionParticipantComponent>();
    const auto SourceId=SourceBody->GetBoundCanonicalEntityId(),TargetId=TargetBody->GetBoundCanonicalEntityId();
    TArray<FOGResolvedEncounterParticipant> Participants;
    if (!BuildWorldParticipants(*Interactor,Participants,Error)) return false;
    const auto* Plan=CastChecked<UOGNativeEncounterDefinition>(BoundDefinition);
    const auto* Source=Participants.FindByPredicate([&](const auto& P){return P.Unit.UnitEntityId==SourceId;});
    const auto* Target=Participants.FindByPredicate([&](const auto& P){return P.Unit.UnitEntityId==TargetId;});
    const auto* SourceRole=Source?Plan->Roles.FindByPredicate([&](const auto& R){return R.Role==Source->Role;}):nullptr;
    const auto* TargetRole=Target?Plan->Roles.FindByPredicate([&](const auto& R){return R.Role==Target->Role;}):nullptr;
    if (!Source || !Target || !SourceRole || !TargetRole || SourceRole->TeamIndex==TargetRole->TeamIndex || !Target->Unit.IsAlive())
    { Error=TEXT("The physical target must be an actual opposing participant in this encounter's source plan."); return false; }
    if (CommandId.IsNone() && ActiveSlot<0)
    { Error=TEXT("Physical input requires an explicit source command or authored active slot."); return false; }
    auto* Game=GetWorld()->GetGameInstance(); auto* Core=Game->GetSubsystem<UOGGameCoreSubsystem>();
    Core->SetPlayerTurnAutoEnabled(false);
    if (!StartEncounter(Participants,Error)) return false;
    const auto* Battle=Core->GetOwnedLuminousTurnBattle();
    const auto* AcceptedSource=Battle?Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==SourceId;}):nullptr;
    FOGNativeBattleCommandSet Commands;
    if (!AcceptedSource || !FOGNativeBattleCommands::BuildFor(*AcceptedSource,Commands,Error)) return false;
    const FOGNativeBattleCommand* Chosen=nullptr;
    for (const auto& Command:Commands.Commands)
    {
        const bool Matches=CommandId.IsNone()?(!Command.bFantasm && ActiveSlot>=0 && Command.ActiveSlot==ActiveSlot &&
            Command.Branch.IsNone() && Command.Mode.IsNone()):Command.Id==CommandId;
        if (!Matches) continue;
        if (Chosen) { Error=TEXT("Physical input requires one exact authored command/branch."); return false; }
        Chosen=&Command;
    }
    if (!Chosen || Chosen->bSelfTarget)
    { Error=TEXT("The physical encounter is admitted; this input has no matching outward source command."); return false; }
    FOGResolvedCombatAction Action; Chosen->BuildAction(*AcceptedSource,{TargetId},Action); Action.ActionId=FOGEntityId::NewId();
    if (auto* Party=Interactor->FindComponentByClass<UOGWorldPartyRuntimeComponent>(); Party && !Party->GetSlots().IsEmpty())
    {
        auto* Runtime=GetWorld()->GetSubsystem<UOGWorldPartyExecutionSubsystem>();
        if (!Runtime || !Runtime->EnsureConfigured(*Party,Error)) return false;
    }
    auto* Execution=Interactor->FindComponentByClass<UOGWorldAbilityExecutionComponent>();
    if (!Execution || !Execution->BeginNativeAction(Action,false,Error))
    {
        if (Error.IsEmpty()) Error=TEXT("The admitted encounter is waiting for its actual source World action runner.");
        Status=TEXT("Physical encounter admitted; requested action has not executed. ")+Error; return false;
    }
    Status=TEXT("Physical engagement accepted; effects await the actual authored contacts."); return true;
}
