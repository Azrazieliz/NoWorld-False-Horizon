#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGEarnedKitBoundaryPreparation.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Content/OGDefinitionLibrary.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

bool UOGGameCoreSubsystem::IsOwnedKitBoundarySettled(const FOGEntityId& Owner,FString& Reason) const
{
    Reason.Reset(); const auto* Battle=OwnedLuminousTurnBattle.Get();
    if (!IsInGameThread() || !Battle || !Owner.IsValid() ||
        !Battle->CanApplyEarnedKitAdmission(Owner,Reason))
    { if (Reason.IsEmpty()) Reason=TEXT("The earned kit has no actual settled native participant."); return false; }
    const auto BattleId=Battle->GetState().BattleId;
    if (const auto* Contact=StagedRulerCommand.Get(); Contact && Contact->ReadStagedAction(BattleId,Owner))
    { Reason=TEXT("The participant's Ruler command still owns its staged physical contact."); return false; }
    auto* World=GetWorld();
    const auto* Presentation=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>():nullptr;
    const bool WorldPresentation=World && World->IsGameWorld() && Presentation &&
        Presentation->GetMode()==EOGPresentationMode::World;
    const bool NeedsBody=Battle->GetState().ExecutionMode==EOGCombatExecutionMode::World || WorldPresentation;
    const auto* Body=World && World->IsGameWorld()?
        UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(World,BattleId,Owner):nullptr;
    if (NeedsBody && !Body)
    { Reason=TEXT("The embodied participant must reconnect before its earned-kit boundary can be established."); return false; }
    if (Body)
    {
        TArray<UOGTurnContactActionComponent*> Contacts; Body->GetComponents<UOGTurnContactActionComponent>(Contacts);
        for (const auto* Contact:Contacts)
            if (Contact && Contact->IsAwaitingAuthoredContact())
            { Reason=TEXT("The actual Turn body is still awaiting its authored physical contact."); return false; }
        TArray<UOGWorldAbilityExecutionComponent*> Executions; Body->GetComponents<UOGWorldAbilityExecutionComponent>(Executions);
        for (const auto* Execution:Executions)
            if (Execution && (Execution->HasActiveCast() || Execution->PendingStart || Execution->bStartingNativeAction))
            { Reason=TEXT("The actual World body still owns an accepted or starting native cast."); return false; }
        TArray<UOGWorldActionRuntimeComponent*> Actions; Body->GetComponents<UOGWorldActionRuntimeComponent>(Actions);
        for (const auto* Action:Actions)
            if (Action && Action->HasActiveAction())
            { Reason=TEXT("The actual source body has not finished its authored action."); return false; }
    }
    return true;
}

bool UOGGameCoreSubsystem::PrepareOwnedEarnedKits(FOGTurnBattle& Candidate,
    FOGPreparedEarnedKitBoundary& Prepared,TArray<TUniquePtr<FOGDefinitionConsumerLease>>& NewConsumers,FString& Error)
{
    Error.Reset(); NewConsumers.Reset(); Prepared=FOGPreparedEarnedKitBoundary();
    const auto* Committed=OwnedLuminousTurnBattle.Get();
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen() ||
        WorldStore->IsWriteTransactionActive() || !Committed || bNativeRecoveryAwaitingWorld ||
        !LastNativeBattleReceipt.IsValid() || !ActiveCombatRulerId.IsValid() ||
        Candidate.GetLog().GetNextSequence()!=Committed->GetLog().GetNextSequence() ||
        !FOGTurnBattleState::StaticStruct()->CompareScriptStruct(&Candidate.GetState(),&Committed->GetState(),0))
    { Error=TEXT("Earned-kit preparation requires the actual committed encounter before its next owning action."); return false; }
    const int64 Tick=GetCanonicalWorldTick(); const auto Receipt=LastNativeBattleReceipt;
    if (!ValidateCanonicalEncounterParticipants(Committed->GetState(),ActiveCombatRulerId,Tick,Error) ||
        !FOGEarnedKitBoundaryPreparation::Prepare(*WorldStore,*Committed,Receipt,Tick,GetOptionalPackageHost(),Prepared,Error)) return false;
    FOGTurnBattle Proposed=Candidate; TArray<FOGNativeEarnedKitAdmission> Accepted;
    const int64 Revision=Proposed.GetNativeAbilityRevision();
    for (const auto& Admission:Prepared.Admissions)
    {
        FString Boundary;
        if (!IsOwnedKitBoundarySettled(Admission.OwnerUnitId,Boundary))
        {
            Prepared.DeferredReasons.Add(Admission.OwnerUnitId,Boundary);
            Prepared.BoundaryDeferredOwners.Add(Admission.OwnerUnitId);
            continue;
        }
        if (!Proposed.ApplyEarnedKitAdmission(Admission,Error)) return false;
        Accepted.Add(Admission);
    }
    Prepared.Admissions=MoveTemp(Accepted);
    const bool Changed=Proposed.GetNativeAbilityRevision()!=Revision;
    if (Changed && !PinEncounterDefinitions(Proposed,NewConsumers,Error)) return false;
    if (OwnedLuminousTurnBattle.Get()!=Committed || LastNativeBattleReceipt!=Receipt || GetCanonicalWorldTick()!=Tick)
    { Error=TEXT("The owning encounter changed while its earned-kit sources were prepared."); NewConsumers.Reset(); return false; }
    Candidate=MoveTemp(Proposed);
    if (!Changed) RememberOwnedEarnedKitAttempt(Prepared);
    return true;
}

bool UOGGameCoreSubsystem::ShouldPrepareOwnedEarnedKits(bool& Should,FString& Error) const
{
    Should=false; Error.Reset();
    const auto* Battle=OwnedLuminousTurnBattle.Get();
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || bSubmittingNativeAction ||
        bNativeRecoveryAwaitingWorld || !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() ||
        !Battle || Battle->GetState().Status!=EOGTurnBattleStatus::Running || !LastNativeBattleReceipt.IsValid()) return true;
    FOGCanonicalReadStamp Stamp;
    if (!WorldStore->TryGetCanonicalReadStamp(Stamp))
    { Error=TEXT("Earned-kit refresh cannot establish its committed source observation."); return false; }
    const auto* Library=UOGDefinitionLibrary::Get(); const int64 Revision=Library?Library->GetRevision():-1;
    if (!LastEarnedKitAttempt.IsSet()) { Should=true; return true; }
    const auto& Previous=LastEarnedKitAttempt.GetValue();
    if (Previous.Store!=WorldStore.Get() || Previous.Stamp!=Stamp || Previous.Battle!=Battle->GetState().BattleId ||
        Previous.Receipt!=LastNativeBattleReceipt || Previous.DefinitionRevision!=Revision || Previous.WorldTick!=GetCanonicalWorldTick())
    { Should=true; return true; }
    // Native/physical settlement can finish after the gameplay receipt, with
    // no new learned state or source publication. Only those owners need polling.
    for (const auto& Owner:Previous.BoundaryDeferredOwners)
    {
        FString Reason;
        if (IsOwnedKitBoundarySettled(Owner,Reason)) { Should=true; return true; }
    }
    return true;
}

void UOGGameCoreSubsystem::RememberOwnedEarnedKitAttempt(const FOGPreparedEarnedKitBoundary& Prepared)
{
    // Use after a no-change preparation or a committed kit-only synchronization.
    // An ordinary action may earn fresh state after preparation, so its new
    // source stamp must be observed independently by the next refresh.
    const auto* Battle=OwnedLuminousTurnBattle.Get(); FOGCanonicalReadStamp Stamp;
    if (!IsInGameThread() || !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() ||
        !Battle || Battle->GetState().Status!=EOGTurnBattleStatus::Running || !LastNativeBattleReceipt.IsValid() ||
        !WorldStore->TryGetCanonicalReadStamp(Stamp))
    { LastEarnedKitAttempt.Reset(); return; }
    FEarnedKitAttempt Attempt; Attempt.Store=WorldStore.Get(); Attempt.Stamp=Stamp;
    Attempt.Battle=Battle->GetState().BattleId; Attempt.Receipt=LastNativeBattleReceipt;
    const auto* Library=UOGDefinitionLibrary::Get(); Attempt.DefinitionRevision=Library?Library->GetRevision():-1;
    Attempt.WorldTick=GetCanonicalWorldTick(); Attempt.BoundaryDeferredOwners=Prepared.BoundaryDeferredOwners;
    LastEarnedKitAttempt=MoveTemp(Attempt);
}
