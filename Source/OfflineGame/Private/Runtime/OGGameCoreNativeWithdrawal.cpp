#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGNativeTurnAgentComponent.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"

bool UOGGameCoreSubsystem::RequestNativeWorldWithdrawal(UOGNativeTurnAgentComponent& Agent,FName PolicyRule,FString& Error)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!AdvanceOwnedWorldCombatTime(Error)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime ||
        bNativeRecoveryAwaitingWorld || !WorldStore || !OwnedLuminousTurnBattle || Agent.Core.Get()!=this ||
        !Agent.Body.IsValid() || Agent.GetWorld()!=GetWorld() || !Agent.ActivePolicy || !Agent.ActivePolicyLease)
    { Error=TEXT("Native withdrawal requires the actual retained agent and canonical World encounter."); return false; }
    const auto& State=OwnedLuminousTurnBattle->GetState();
    const auto* Pawn=Cast<APawn>(Agent.GetOwner());
    const auto* Source=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Agent.BoundUnitId;});
    if (Agent.BoundBattleId!=State.BattleId || !Source || !Source->CanAct() || (Pawn && Cast<APlayerController>(Pawn->GetController())) ||
        !Agent.Body->IsCurrentPhysicalBodyFor(State.BattleId,Agent.BoundUnitId) ||
        UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),State.BattleId,Agent.BoundUnitId)!=Agent.GetOwner() ||
        !Agent.ActivePolicyLease->ValidateAsset(FSoftObjectPath(Agent.ActivePolicy.Get()),Error))
    { if (Error.IsEmpty()) Error=TEXT("This retreat request does not belong to an actual autonomous participant."); return false; }
    FName Phase; const FOGNativeWorldWithdrawalRule* Decision=nullptr;
    if (!Agent.ReadCanonicalPhase(*Source,Phase,Error) || !Agent.BuildWorldWithdrawalDecision(*OwnedLuminousTurnBattle,Phase,Decision,Error) ||
        !Decision || Decision->RuleId!=PolicyRule)
    { if (Error.IsEmpty()) Error=TEXT("The authored autonomous withdrawal decision is no longer applicable."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Definition=Library?Cast<UOGNativeEncounterDefinition>(Library->Resolve(TEXT("encounter"),State.EncounterDefinitionId)):nullptr;
    const auto* Rule=Definition?Definition->WorldDisengagementRules.FindByPredicate([&](const auto& R){return R.RuleId==Decision->EncounterRuleId;}):nullptr;
    if (!Rule || Rule->Scope!=EOGWorldWithdrawalScope::Individual)
    { Error=TEXT("An independent agent may only request its own authored physical disengagement."); return false; }
    const auto Frozen=*Rule; const auto SourceId=Agent.BoundUnitId;
    TGuardValue<bool> Guard(bSubmittingNativeAction,true);
    return ExecuteWorldCombatMutation(TEXT("combat.world_withdrawal_changed"),nullptr,INDEX_NONE,false,
        [&](FOGTurnBattle& Candidate,FString& E)
        {
            const FOGNativeWorldWithdrawalRule* Current=nullptr;
            if (!Agent.BuildWorldWithdrawalDecision(Candidate,Phase,Current,E) || !Current || Current->RuleId!=PolicyRule ||
                Current->EncounterRuleId!=Frozen.RuleId)
            { if (E.IsEmpty()) E=TEXT("The canonical transaction changed the agent's applicable retreat."); return false; }
            return Candidate.RequestWorldWithdrawal(SourceId,Frozen,E);
        },Error);
}
bool UOGGameCoreSubsystem::CancelNativeWorldWithdrawal(UOGNativeTurnAgentComponent& Agent,FString& Error)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime ||
        bNativeRecoveryAwaitingWorld || !WorldStore || !OwnedLuminousTurnBattle || Agent.Core.Get()!=this || !Agent.Body.IsValid())
    { Error=TEXT("Native withdrawal cancellation requires its current canonical agent."); return false; }
    const auto& State=OwnedLuminousTurnBattle->GetState(); const auto* Pawn=Cast<APawn>(Agent.GetOwner());
    if (State.BattleId!=Agent.BoundBattleId || (Pawn && Cast<APlayerController>(Pawn->GetController())) ||
        !Agent.Body->IsCurrentPhysicalBodyFor(State.BattleId,Agent.BoundUnitId))
    { Error=TEXT("An agent cannot cancel another physical participant's retreat."); return false; }
    const auto* Pending=State.WorldWithdrawalRequests.Find(Agent.BoundUnitId); if (!Pending) return true;
    if (Pending->Rule.Scope!=EOGWorldWithdrawalScope::Individual || Pending->WithdrawingUnits.Num()!=1 ||
        Pending->WithdrawingUnits[0]!=Agent.BoundUnitId)
    { Error=TEXT("This pending retreat is owned by a different group command authority."); return false; }
    const auto Source=Agent.BoundUnitId; TGuardValue<bool> Guard(bSubmittingNativeAction,true);
    return ExecuteWorldCombatMutation(TEXT("combat.world_withdrawal_changed"),nullptr,INDEX_NONE,false,
        [&](FOGTurnBattle& Candidate,FString& E){return Candidate.CancelWorldWithdrawal(Source,E);},Error);
}
