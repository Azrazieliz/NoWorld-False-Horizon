#include "Combat/OGNativeTurnAgentComponent.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "GameFramework/Actor.h"

bool UOGNativeTurnAgentComponent::StepHeldWorldCast(FName Phase,bool& Replaced,FString& Error)
{
    Replaced=false; Error.Reset();
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle || !ActivePolicy || Battle->GetState().BattleId!=BoundBattleId ||
        Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::World || !Body.IsValid() ||
        !Body->IsCurrentPhysicalBodyFor(BoundBattleId,BoundUnitId))
    { Error=TEXT("A held-cast decision requires its actual autonomous World body."); return false; }
    if (ActivePolicy->WorldHeldCastRules.IsEmpty()) return true;
    const auto* Source=Battle->GetState().Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==BoundUnitId;});
    const auto HeldId=Battle->GetUnitWorldCast(BoundUnitId);
    auto* Execution=GetOwner()->FindComponentByClass<UOGWorldAbilityExecutionComponent>();
    const auto* Actions=GetOwner()->FindComponentByClass<UOGWorldActionRuntimeComponent>();
    FOGResolvedCombatAction Accepted; FOGWorldAbilitySpecification AcceptedSpec; TSet<int32> Completed; int64 StartedAt=0;
    if (!Source || !Source->CanAct() || !HeldId.IsValid() || !Execution || Execution->GetActiveCastId()!=HeldId ||
        !Execution->IsAcceptedBodyCurrent() || !Actions || !Actions->IsCanonicalActionFor(BoundBattleId,HeldId) ||
        !Battle->ReadWorldCastRecovery(HeldId,Accepted,AcceptedSpec,Completed,StartedAt) || Accepted.SourceUnitId!=BoundUnitId)
    { Error=TEXT("The autonomous response has no matching accepted cast, source motion and authored action window."); return false; }
    const int64 ObservedLogSequence=Battle->GetLog().GetNextSequence();
    const int64 ObservedAbilityRevision=Battle->GetNativeAbilityRevision();

    TArray<int32> Ordered;
    for (int32 Index=0;Index<ActivePolicy->WorldHeldCastRules.Num();++Index) Ordered.Add(Index);
    Ordered.Sort([&](int32 A,int32 B)
    {
        const auto& Left=ActivePolicy->WorldHeldCastRules[A]; const auto& Right=ActivePolicy->WorldHeldCastRules[B];
        return Left.Priority!=Right.Priority?Left.Priority>Right.Priority:Left.RuleId.LexicalLess(Right.RuleId);
    });
    for (const int32 Index:Ordered)
    {
        const auto& Response=ActivePolicy->WorldHeldCastRules[Index];
        if ((!Response.HeldSkillId.IsEmpty() && Response.HeldSkillId!=Accepted.SkillId) ||
            (!Response.RequiredPhase.IsNone() && Response.RequiredPhase!=Phase) || Completed.Num()<Response.MinimumCompletedSteps ||
            (Response.bRequireAllStepsComplete && Completed.Num()!=AcceptedSpec.Steps.Num())) continue;
        TArray<FOGEntityId> Context;
        if (Response.ConditionTarget==EOGNativeHeldCastConditionTarget::Self) Context.Add(BoundUnitId);
        else if (Response.ConditionTarget==EOGNativeHeldCastConditionTarget::AcceptedFocus)
        { if (!Accepted.TargetUnitIds.IsEmpty()) Context.Add(Accepted.TargetUnitIds[0]); }
        else Context=Accepted.TargetUnitIds;
        if (Context.IsEmpty()) continue;
        const bool Every=Response.ConditionTarget==EOGNativeHeldCastConditionTarget::EveryAcceptedTarget;
        bool Eligible=Every;
        for (const auto& Id:Context)
        {
            const auto* Target=Battle->GetState().Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Id;});
            bool Pass=false;
            if (!Target)
            { Error=TEXT("The held cast lost one of its actual accepted participants."); return false; }
            if (!Battle->EvaluateNativeMechanicalCondition(Response.Condition,*Source,*Target,Pass,Error)) return false;
            if (Every && !Pass) { Eligible=false; break; }
            if (!Every && Pass) { Eligible=true; break; }
        }
        if (!Eligible) continue;

        FOGResolvedCombatAction Proposal; FName Selected; FString Unavailable;
        if (!ActivePolicy->BuildDecision(Battle->GetState(),BoundUnitId,Phase,Proposal,Selected,Unavailable,nullptr,Response.ReplacementRuleId)) continue;
        const auto* Rule=ActivePolicy->Rules.FindByPredicate([&](const auto& Row){return Row.RuleId==Selected;});
        const auto* Timing=Battle->FindWorldAbility(*Source,Proposal.SkillId);
        if (!Rule || !Timing) continue;
        bool TargetsEligible=true;
        for (const auto& Id:Proposal.TargetUnitIds)
        {
            const auto* Target=Battle->GetState().Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Id;});
            bool Pass=false;
            if (!Target) { TargetsEligible=false; break; }
            if (!Battle->EvaluateNativeMechanicalCondition(Rule->Condition,*Source,*Target,Pass,Error)) return false;
            if (!Pass) { TargetsEligible=false; break; }
        }
        if (!TargetsEligible) continue;
        const auto Destination=Source->SkillSet.IsUltimate(Proposal.SkillId)?EOGActionCancelDestination::Ultimate:EOGActionCancelDestination::Skill;
        if (!Actions->CanCancelTo(Destination)) continue;
        AActor* Focus=Proposal.TargetUnitIds.IsEmpty()?nullptr:
            UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BoundBattleId,Proposal.TargetUnitIds[0]);
        if (!Proposal.TargetUnitIds.IsEmpty() && !Focus) continue;
        if (Focus && Focus!=GetOwner())
        {
            bool NeedsApproach=false; float AuthoredRange=0.f;
            if (!Execution->ReadAuthoredTargetApproach(*Timing,*Focus,NeedsApproach,AuthoredRange,Unavailable) || NeedsApproach) continue;
        }

        const TWeakObjectPtr<AActor> OriginalBody(GetOwner());
        const auto OriginalRotation=GetOwner()->GetActorQuat();
        if (Focus && Focus!=GetOwner())
        {
            const auto Direction=Focus->GetActorLocation()-GetOwner()->GetActorLocation();
            if (!Direction.IsNearlyZero()) GetOwner()->SetActorRotation(FRotator(0,Direction.Rotation().Yaw,0));
        }
        // The existing native receiver previews affordability and enforces
        // the current cancellation window before committing another action.
        // The AI does not cancel first or synthesize replacement contacts.
        if (Execution->BeginNativeAction(Proposal,true,Unavailable)) { Replaced=true; return true; }
        const auto* Current=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
        if (!Current || Current->GetState().BattleId!=BoundBattleId ||
            Current->GetUnitWorldCast(BoundUnitId)!=HeldId || !Body.IsValid() ||
            !Body->IsCurrentPhysicalBodyFor(BoundBattleId,BoundUnitId) || !OriginalBody.IsValid() ||
            Execution->GetActiveCastId()!=HeldId || !Execution->IsAcceptedBodyCurrent())
        { Error=Unavailable.IsEmpty()?TEXT("The actual cast changed while resolving its authored replacement."):Unavailable; return false; }
        OriginalBody->SetActorRotation(OriginalRotation);
        // A failed attempt can publish native callbacks. Continue only while
        // the same canonical battle object and accepted cast remain current.
        if (Current!=Battle || Current->GetLog().GetNextSequence()!=ObservedLogSequence ||
            Current->GetNativeAbilityRevision()!=ObservedAbilityRevision)
        { Error=TEXT("The encounter projection changed while selecting a held-cast replacement."); return false; }
    }
    return true;
}
