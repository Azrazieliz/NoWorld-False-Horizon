#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "World/OGCharacterWorldStateService.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"

namespace
{
const UOGNativeEncounterDefinition* WithdrawalDefinition(const FOGTurnBattleState& State)
{
    const auto* Library=UOGDefinitionLibrary::Get();
    return Library?Cast<UOGNativeEncounterDefinition>(Library->Resolve(TEXT("encounter"),State.EncounterDefinitionId)):nullptr;
}
FOGEntityId ActualControlledUnit(UWorld* World,const FOGTurnBattleState& State)
{
    auto* Player=World?UGameplayStatics::GetPlayerController(World,0):nullptr;
    const auto* Body=Player?Player->GetPawn():nullptr;
    const auto* Binding=Body?Body->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>():nullptr;
    return Player && Player->IsLocalController() && Binding &&
        Binding->IsCurrentPhysicalBodyFor(State.BattleId,Binding->GetBoundUnitId())?Binding->GetBoundUnitId():FOGEntityId();
}
}
bool UOGGameCoreSubsystem::RequestOwnedWorldWithdrawal(const FOGContentId& RuleId,FString& Error)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!AdvanceOwnedWorldCombatTime(Error)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime ||
        bNativeRecoveryAwaitingWorld || !WorldStore || !OwnedLuminousTurnBattle)
    { Error=TEXT("There is no settled native World encounter to withdraw from."); return false; }
    const auto& State=OwnedLuminousTurnBattle->GetState();
    const auto* Definition=WithdrawalDefinition(State);
    const auto* Rule=Definition?Definition->WorldDisengagementRules.FindByPredicate([&](const auto& R){return R.RuleId==RuleId;}):nullptr;
    const auto Initiator=ActualControlledUnit(GetWorld(),State);
    if (!Rule || !Initiator.IsValid() || !Rule->Validate(Error))
    { if (Error.IsEmpty()) Error=TEXT("This encounter has no matching authored withdrawal for the actual controlled participant."); return false; }
    const auto Frozen=*Rule;
    FOGTurnBattle Preview=*OwnedLuminousTurnBattle;
    if (!Preview.RequestWorldWithdrawal(Initiator,Frozen,Error)) return false;
    const auto* Request=Preview.GetState().WorldWithdrawalRequests.Find(Initiator);
    if (!Request) return false;
    for (const auto& Id:Request->WithdrawingUnits)
    {
        bool Allowed=Id==ActiveCombatRulerId;
        if (!Allowed && !FOGCharacterWorldStateService(*WorldStore).CanCommandIndividual(
            ActiveCombatRulerId,Id,GetCanonicalWorldTick(),NAME_None,Allowed,Error)) return false;
        if (!Allowed) { Error=TEXT("The retreat request cannot command an independent participant."); return false; }
    }
    TGuardValue<bool> Guard(bSubmittingNativeAction,true);
    return ExecuteWorldCombatMutation(TEXT("combat.world_withdrawal_changed"),nullptr,INDEX_NONE,false,
        [&](FOGTurnBattle& Candidate,FString& E){return Candidate.RequestWorldWithdrawal(Initiator,Frozen,E);},Error);
}
bool UOGGameCoreSubsystem::CancelOwnedWorldWithdrawal(FString& Error)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime ||
        bNativeRecoveryAwaitingWorld || !OwnedLuminousTurnBattle)
    { Error=TEXT("There is no settled World withdrawal to cancel."); return false; }
    const auto& State=OwnedLuminousTurnBattle->GetState(); const auto Controlled=ActualControlledUnit(GetWorld(),State);
    FOGEntityId Initiator;
    for (const auto& Pair:State.WorldWithdrawalRequests)
        if (Pair.Value.WithdrawingUnits.Contains(Controlled)) { Initiator=Pair.Key; break; }
    if (!Initiator.IsValid()) return true;
    TGuardValue<bool> Guard(bSubmittingNativeAction,true);
    return ExecuteWorldCombatMutation(TEXT("combat.world_withdrawal_changed"),nullptr,INDEX_NONE,false,
        [&](FOGTurnBattle& Candidate,FString& E){return Candidate.CancelWorldWithdrawal(Initiator,E);},Error);
}
bool UOGGameCoreSubsystem::AdvanceWorldWithdrawals(FString& Error)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!OwnedLuminousTurnBattle || OwnedLuminousTurnBattle->GetState().Status!=EOGTurnBattleStatus::Running ||
        OwnedLuminousTurnBattle->GetState().ExecutionMode!=EOGCombatExecutionMode::World) return true;
    TArray<FOGEntityId> Requests; OwnedLuminousTurnBattle->GetState().WorldWithdrawalRequests.GetKeys(Requests);
    Requests.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Initiator:Requests)
    {
        if (!OwnedLuminousTurnBattle || OwnedLuminousTurnBattle->GetState().Status!=EOGTurnBattleStatus::Running) break;
        const auto& State=OwnedLuminousTurnBattle->GetState();
        const auto* Pending=State.WorldWithdrawalRequests.Find(Initiator); if (!Pending) continue;
        const auto Request=*Pending;
        const auto* Definition=WithdrawalDefinition(State);
        const auto* Current=Definition?Definition->WorldDisengagementRules.FindByPredicate([&](const auto& R){return R.RuleId==Request.Rule.RuleId;}):nullptr;
        if (!Current || !FOGWorldDisengagementRule::StaticStruct()->CompareScriptStruct(Current,&Request.Rule,0))
        { Error=TEXT("Pending withdrawal requires its exact retained encounter rule."); return false; }
        bool Eligible=true;
        for (const auto& Id:Request.WithdrawingUnits)
        {
            const auto* Unit=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Id;});
            if (!Unit || Unit->Presence==EOGCombatPresence::Removed) { Eligible=false; break; }
            if (!Unit->IsAlive() || (Unit->Presence==EOGCombatPresence::Reserve && State.WorldPartyMembers.Contains(Id))) continue;
            auto* Body=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),State.BattleId,Id);
            if (!Body || Body->GetActorLocation().ContainsNaN()) { Eligible=false; break; }
            for (const auto& Opponent:State.Units)
            {
                if (Opponent.TeamIndex==Unit->TeamIndex || !Opponent.IsLivingFieldTarget()) continue;
                auto* Other=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),State.BattleId,Opponent.UnitEntityId);
                if (!Other || Other->GetActorLocation().ContainsNaN()) { Eligible=false; break; }
                bool Condition=false;
                if (!OwnedLuminousTurnBattle->EvaluateNativeMechanicalCondition(Request.Rule.Condition,*Unit,Opponent,Condition,Error)) return false;
                if (!Condition || FVector::DistSquared(Body->GetActorLocation(),Other->GetActorLocation())<
                    FMath::Square(static_cast<double>(Request.Rule.MinimumSeparationCentimeters)))
                { Eligible=false; break; }
                if (Request.Rule.bRequireBrokenLineOfSight)
                {
                    FCollisionQueryParams Query(SCENE_QUERY_STAT(NoWorldWithdrawal),true,Other); FHitResult Hit;
                    const bool HitSomething=GetWorld()->LineTraceSingleByChannel(Hit,Other->GetActorLocation(),
                        Body->GetActorLocation(),Request.Rule.VisibilityChannel,Query);
                    if (!HitSomething || Hit.GetActor()==Body) { Eligible=false; break; }
                }
            }
            if (!Eligible) break;
        }
        const bool NeedsTransition=Eligible?(Request.EligibleSinceMilliseconds<0 ||
            State.WorldElapsedMilliseconds-Request.EligibleSinceMilliseconds>=Request.Rule.ContinuousEligibilityMilliseconds):
            Request.EligibleSinceMilliseconds>=0;
        if (!NeedsTransition) continue;
        TGuardValue<bool> Guard(bSubmittingNativeAction,true);
        if (!ExecuteWorldCombatMutation(TEXT("combat.world_withdrawal_changed"),nullptr,INDEX_NONE,false,
            [&](FOGTurnBattle& Candidate,FString& E){return Candidate.ObserveWorldWithdrawal(Initiator,Eligible,E);},Error)) return false;
    }
    return true;
}
