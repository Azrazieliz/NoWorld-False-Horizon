#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGNativeBattlefieldSubsystem.h"
#include "Engine/World.h"

bool UOGGameCoreSubsystem::SettleNativeCombatFieldObservations(FOGTurnBattle& Candidate,FString& Error)
{
    if (!bSubmittingNativeAction || !bEvaluatingCanonicalCombatTransaction ||
        !WorldStore || !WorldStore->IsWriteTransactionActive())
    { Error=TEXT("Field consequences require their owning canonical action transaction."); return false; }
    TGuardValue<bool> Mutating(Candidate.bCombatMutationCandidate,true);
    // Reactions can change allegiance, presence, conditions or field lifetime.
    // Continue the existing queue executor until its resulting field view is
    // stable. The enclosing root owns the unchanged authored activation budget.
    for (;;)
    {
        const int64 Sequence=Candidate.GetLog().GetNextSequence();
        if (!Candidate.RefreshNativeFields(Error) || !Candidate.ResolveNativeReactions(Error) ||
            !Candidate.ResolvePendingReplacementsMutating(Error) || !Candidate.ResolveNativeReactions(Error)) return false;
        if (Candidate.GetLog().GetNextSequence()==Sequence) return Candidate.ValidateCombatSequenceAdmission(Error);
    }
}

FOGCombatFieldWitnessResolver UOGGameCoreSubsystem::MakeCanonicalCombatFieldWitnessResolver()
{
    const TWeakObjectPtr<UOGGameCoreSubsystem> Owner(this); const auto* Expected=WorldStore.Get();
    return [Owner,Expected](const FOGTurnBattleState& State,const FOGNativeCombatFieldSpecification& Spec,
        FOGNativeFieldInstance& Field,FString& Error)
    {
        auto* Core=Owner.Get(); auto* Store=Core?Core->GetWorldStore():nullptr;
        if (!IsInGameThread() || !Core || !Core->IsCoreReady() || !Store || Store!=Expected || !Store->IsOpen() ||
            (Store->IsWriteTransactionActive() && (!Core->bSubmittingNativeAction || !Core->bEvaluatingCanonicalCombatTransaction)))
        { Error=TEXT("Native field witnesses require the current canonical World or its owned action transaction."); return false; }
        auto* World=Core->GetWorld(); auto* Fields=World?World->GetSubsystem<UOGNativeBattlefieldSubsystem>():nullptr;
        if (!Fields) { Error=TEXT("The actual native battlefield World is unavailable."); return false; }
        return Fields->CaptureWitness(State,Spec,Field,Error);
    };
}
