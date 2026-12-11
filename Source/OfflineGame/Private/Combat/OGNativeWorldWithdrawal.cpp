#include "Combat/OGNativeTurnAgentComponent.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "World/OGWorldSimulationReceiver.h"
#include "Content/OGDefinitionLibrary.h"
#include "AIController.h"
#include "Navigation/PathFollowingComponent.h"
#include "GameFramework/Pawn.h"
#include "Engine/World.h"
#include "EngineUtils.h"

bool UOGNativeTurnAgentComponent::BuildWorldWithdrawalDecision(const FOGTurnBattle& Battle,FName Phase,
    const FOGNativeWorldWithdrawalRule*& Out,FString& Error) const
{
    Out=nullptr; const auto& State=Battle.GetState();
    const auto* Source=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==BoundUnitId;});
    if (!ActivePolicy || State.ExecutionMode!=EOGCombatExecutionMode::World || !Source || !Source->CanAct()) return true;
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Encounter=Library?Cast<UOGNativeEncounterDefinition>(Library->Resolve(TEXT("encounter"),State.EncounterDefinitionId)):nullptr;
    if (!Encounter) { Error=TEXT("Autonomous retreat requires the actual retained encounter definition."); return false; }
    for (const auto& Rule:ActivePolicy->WorldWithdrawalRules)
    {
        if (!Rule.RequiredPhase.IsNone() && Rule.RequiredPhase!=Phase) continue;
        const auto* Physical=Encounter->WorldDisengagementRules.FindByPredicate([&](const auto& R){return R.RuleId==Rule.EncounterRuleId;});
        if (!Physical || Physical->Scope!=EOGWorldWithdrawalScope::Individual)
        { Error=TEXT("An individual agent's retreat cannot borrow another rule or command its entire team."); return false; }
        bool HasOpponent=false,Matches=Rule.bRequireEveryOpponent;
        for (const auto& Target:State.Units)
        {
            if (Target.TeamIndex==Source->TeamIndex || !Target.IsLivingFieldTarget()) continue;
            HasOpponent=true; bool Pass=false;
            if (!Battle.EvaluateNativeMechanicalCondition(Rule.Condition,*Source,Target,Pass,Error)) return false;
            if (Rule.bRequireEveryOpponent && !Pass) { Matches=false; break; }
            if (!Rule.bRequireEveryOpponent && Pass) { Matches=true; break; }
        }
        if (!HasOpponent || !Matches) continue;
        if (!Out || Rule.Priority>Out->Priority || (Rule.Priority==Out->Priority && Rule.RuleId.LexicalLess(Out->RuleId))) Out=&Rule;
    }
    return true;
}
bool UOGNativeTurnAgentComponent::StepWorldWithdrawal(FName Phase,bool& Handled,FString& Error)
{
    Handled=false;
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle) return true;
    const FOGNativeWorldWithdrawalRule* Selected=nullptr;
    if (!BuildWorldWithdrawalDecision(*Battle,Phase,Selected,Error)) return false;
    const auto* Pending=Battle->GetState().WorldWithdrawalRequests.Find(BoundUnitId);
    if (!Selected)
    {
        if (Pending)
        {
            if (!Core->CancelNativeWorldWithdrawal(*this,Error)) return false;
            StopAbilityApproach();
        }
        return true;
    }
    const auto Choice=*Selected;
    if (Pending && Pending->Rule.RuleId!=Choice.EncounterRuleId)
    { if (!Core->CancelNativeWorldWithdrawal(*this,Error)) return false; Pending=nullptr; StopAbilityApproach(); }
    if (!Pending && !Core->RequestNativeWorldWithdrawal(*this,Choice.RuleId,Error)) return false;
    if (Core->IsNativeCombatHandoffPending())
    { Handled=true; Status=Core->NativeCombatHandoffStatus; return true; }
    Battle=Core->GetOwnedLuminousTurnBattle();
    if (!Battle || Battle->GetState().Status!=EOGTurnBattleStatus::Running) return true;
    Pending=Battle->GetState().WorldWithdrawalRequests.Find(BoundUnitId); if (!Pending) return true;
    Handled=true; const auto PhysicalRule=Pending->Rule;
    const auto& State=Battle->GetState();
    const auto* Source=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==BoundUnitId;});
    auto* Pawn=Cast<APawn>(GetOwner()); auto* Controller=Pawn?Cast<AAIController>(Pawn->GetController()):nullptr;
    if (!Source || !Controller) { StopAbilityApproach(); Status=TEXT("Authored withdrawal awaits this body's existing native movement controller."); return true; }
    auto FitsPhysicalConditions=[&](const FVector& Position,const AActor* Anchor)
    {
        if (Position.ContainsNaN()) return false;
        for (const auto& Opponent:State.Units)
        {
            if (Opponent.TeamIndex==Source->TeamIndex || !Opponent.IsLivingFieldTarget()) continue;
            auto* Other=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BoundBattleId,Opponent.UnitEntityId);
            if (!Other || Other->GetActorLocation().ContainsNaN() || FVector::DistSquared(Position,Other->GetActorLocation())<
                FMath::Square(static_cast<double>(PhysicalRule.MinimumSeparationCentimeters))) return false;
            if (PhysicalRule.bRequireBrokenLineOfSight)
            {
                FCollisionQueryParams Query(SCENE_QUERY_STAT(NoWorldRetreatDestination),true,Other); FHitResult Hit;
                Query.AddIgnoredActor(Pawn); if (Anchor) Query.AddIgnoredActor(Anchor);
                if (!GetWorld()->LineTraceSingleByChannel(Hit,Other->GetActorLocation(),Position,PhysicalRule.VisibilityChannel,Query)) return false;
            }
        }
        return true;
    };
    if (FitsPhysicalConditions(Pawn->GetActorLocation(),nullptr))
    { StopAbilityApproach(); Status=TEXT("Holding actual withdrawal conditions for the encounter's authored interval."); return true; }
    if (Choice.DestinationTag.IsNone())
    { StopAbilityApproach(); Status=TEXT("Withdrawal remains pending until this body's actual physical situation permits it."); return true; }
    bool Found=false; FOGWorldPresenceRecord Presence;
    if (!Core->GetWorldStore()->TryReadWorldPresence(BoundUnitId,Found,Presence,Error) || !Found) return false;
    AActor* Destination=nullptr; double BestDistance=MAX_dbl;
    for (TActorIterator<AActor> It(GetWorld());It;++It)
    {
        if (!IsValid(*It) || It->IsActorBeingDestroyed()) continue;
        const auto* Anchor=It->FindComponentByClass<UOGWorldRetreatAnchorComponent>();
        if (!Anchor || Anchor->DestinationTag!=Choice.DestinationTag || Anchor->LocationId!=Presence.LocationId ||
            !FitsPhysicalConditions(It->GetActorLocation(),*It)) continue;
        const double Distance=FVector::DistSquared(It->GetActorLocation(),Pawn->GetActorLocation());
        if (Distance<BestDistance) { BestDistance=Distance; Destination=*It; }
    }
    if (!Destination) { StopAbilityApproach(); Status=TEXT("No actual authored retreat anchor currently satisfies the encounter's physical conditions."); return true; }
    if (!MoveAbilityApproach(*Controller,*Destination,Choice.NavigationAcceptanceRadiusCentimeters,false))
    { StopAbilityApproach(); Status=TEXT("The actual navigation path cannot reach the authored retreat destination."); return true; }
    Status=TEXT("Withdrawing along the actual native path; canonical disengagement still awaits physical evidence."); return true;
}
