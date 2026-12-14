#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGHistoricalReplayStorage.h"
#include "Engine/GameInstance.h"

bool UOGGameCoreSubsystem::ReadCombatHistory(TArray<FOGCombatHistoryView>& Out,FString& Error) const
{
    Out.Reset();
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() ||
        !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("Combat history requires your current Ruler and World."); return false; }
    return FOGCombatHistoryService(*WorldStore).List(Session->BoundRulerId,Out,Error);
}
bool UOGGameCoreSubsystem::ReadCombatHistoryEntry(const FOGEntityId& Battle,FOGCombatHistoryView& Out,FString& Error) const
{
    Out={};
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen() ||
        WorldStore->IsWriteTransactionActive() || !Session || !Session->IsBoundToStoredRuler() || !Battle.IsValid())
    { Error=TEXT("A historical encounter requires your current Ruler and settled World."); return false; }
    FOGCombatHistoryView Selected;
    if (!FOGCombatHistoryService(*WorldStore).Read(Battle,Session->BoundRulerId,Selected,Error)) return false;
    Out=MoveTemp(Selected); return true;
}
bool UOGGameCoreSubsystem::ReadCombatHistoryPage(const FOGWorldEventCursor& Before,int32 Limit,
    TArray<FOGCombatHistoryView>& Out,FOGWorldEventCursor& Next,FString& Error) const
{
    Out.Reset(); Next={};
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen() ||
        !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("Combat history requires your current Ruler and World."); return false; }
    return FOGCombatHistoryService(*WorldStore).ListPage(Session->BoundRulerId,Before,Limit,Out,Next,Error);
}
bool UOGGameCoreSubsystem::ReadCombatHistoryRecordPage(const FOGEntityId& Battle,const FOGCombatRecordCursor& Before,
    int32 ReceiptBudget,FOGCombatRecordPage& Out,FString& Error) const
{
    Out={};
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen() ||
        WorldStore->IsWriteTransactionActive() || !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("The original encounter requires the current Ruler and settled World."); return false; }
    return FOGCombatHistoryService(*WorldStore).ReadRecordPage(Battle,Session->BoundRulerId,Before,ReceiptBudget,Out,Error);
}
bool UOGGameCoreSubsystem::OpenHistoricalCombatReplay(const FOGEntityId& Battle,EOGHistoricalTeamMode Mode,FString& Error)
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || bSubmittingNativeAction || bSubmittingHistoricalReplay ||
        !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() || !Session || !Session->IsBoundToStoredRuler() ||
        (OwnedLuminousTurnBattle && OwnedLuminousTurnBattle->GetState().Status==EOGTurnBattleStatus::Running))
    { Error=TEXT("Historical replay opens after the current canonical encounter and action have settled."); return false; }
    TGuardValue<bool> Guard(bSubmittingHistoricalReplay,true); TGuardValue<bool> NativeGuard(bSubmittingNativeAction,true);
    auto Candidate=MakeUnique<FOGHistoricalCombatReplay>();
    if (!Candidate->Open(*WorldStore,Session->BoundRulerId,Battle,Mode,GetCanonicalWorldTick(),GetOptionalPackageHost(),Error)) return false;
    if (!FOGHistoricalReplayStorage::Save(*Candidate,Error)) return false;
    HistoricalCombatReplay=MoveTemp(Candidate); return true;
}
bool UOGGameCoreSubsystem::ReadSavedHistoricalExercises(TArray<FOGHistoricalExerciseView>& Out,FString& Error) const
{
    Out.Reset();
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen() ||
        !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("Saved historical exercises require your current Ruler and World."); return false; }
    return FOGHistoricalReplayStorage::List(Session->BoundRulerId,Out,Error);
}
bool UOGGameCoreSubsystem::ReadSavedHistoricalExercisesPage(const FOGHistoricalExerciseCursor& Before,
    int32 Limit,TArray<FOGHistoricalExerciseView>& Out,FOGHistoricalExerciseCursor& Next,FString& Error) const
{
    Out.Reset(); Next={};
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen() ||
        WorldStore->IsWriteTransactionActive() || !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("Saved historical exercises require your settled World and Ruler."); return false; }
    return FOGHistoricalReplayStorage::ListPage(Session->BoundRulerId,Before,Limit,Out,Next,Error);
}
bool UOGGameCoreSubsystem::ResumeHistoricalExercise(const FOGEntityId& SavedSession,FString& Error,const FString& ExpectedHash)
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || bSubmittingNativeAction || bSubmittingHistoricalReplay ||
        !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() || !Session || !Session->IsBoundToStoredRuler() ||
        (OwnedLuminousTurnBattle && OwnedLuminousTurnBattle->GetState().Status==EOGTurnBattleStatus::Running))
    { Error=TEXT("Historical exercise recovery waits for the current World encounter and action to settle."); return false; }
    TGuardValue<bool> Guard(bSubmittingHistoricalReplay,true); TGuardValue<bool> NativeGuard(bSubmittingNativeAction,true);
    FString Input;
    if (!FOGHistoricalReplayStorage::Load(Session->BoundRulerId,SavedSession,Input,Error)) return false;
    if (!ExpectedHash.IsEmpty())
    {
        FOGHistoricalExerciseView View;
        if (!FOGHistoricalCombatReplay::DescribeCheckpoint(Input,View,Error)) return false;
        if (!View.CheckpointHash.Equals(ExpectedHash,ESearchCase::CaseSensitive))
        { Error=TEXT("The saved exercise changed. Refresh the list before continuing."); return false; }
    }
    auto Candidate=MakeUnique<FOGHistoricalCombatReplay>();
    if (!Candidate->RestoreCheckpoint(*WorldStore,Session->BoundRulerId,Input,GetCanonicalWorldTick(),Error)) return false;
    HistoricalCombatReplay=MoveTemp(Candidate); return true;
}
bool UOGGameCoreSubsystem::RemoveSavedHistoricalExercise(const FOGEntityId& SavedSession,FString& Error,const FString& ExpectedHash)
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || bSubmittingHistoricalReplay ||
        !WorldStore || !WorldStore->IsOpen() || !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("Saved historical exercises require your current Ruler and World."); return false; }
    TGuardValue<bool> Guard(bSubmittingHistoricalReplay,true);
    if (!FOGHistoricalReplayStorage::Remove(Session->BoundRulerId,SavedSession,Error,ExpectedHash)) return false;
    if (HistoricalCombatReplay && HistoricalCombatReplay->GetSessionId()==SavedSession) HistoricalCombatReplay.Reset();
    return true;
}
void UOGGameCoreSubsystem::CloseHistoricalCombatReplay()
{ if (IsInGameThread() && !bSubmittingHistoricalReplay) HistoricalCombatReplay.Reset(); }
bool UOGGameCoreSubsystem::SubmitHistoricalReplayCommand(const FOGEntityId& Source,const FOGContentId& Skill,
    const TArray<FOGEntityId>& Targets,FString& Error)
{
    FOGHistoricalActionReview Review;
    if (!IsInGameThread() || !HistoricalCombatReplay || bReleasingCanonicalRuntime || bSubmittingHistoricalReplay)
    { Error=TEXT("No settled historical exercise is open."); return false; }
    if (!HistoricalCombatReplay->Preview(Source,Skill,Targets,Review,Error)) return false;
    return SubmitHistoricalReplayReview(Review,Error);
}
bool UOGGameCoreSubsystem::SubmitHistoricalReplayReview(const FOGHistoricalActionReview& Review,FString& Error)
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bSubmittingNativeAction || bSubmittingHistoricalReplay || bReleasingCanonicalRuntime ||
        !HistoricalCombatReplay || !Session || !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() ||
        (OwnedLuminousTurnBattle && OwnedLuminousTurnBattle->GetState().Status==EOGTurnBattleStatus::Running) ||
        !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=HistoricalCombatReplay->GetHistory().RulerId)
    { Error=TEXT("The historical exercise is no longer bound to this Ruler."); return false; }
    TGuardValue<bool> Guard(bSubmittingHistoricalReplay,true); TGuardValue<bool> NativeGuard(bSubmittingNativeAction,true);
    auto Candidate=MakeUnique<FOGHistoricalCombatReplay>(*HistoricalCombatReplay);
    if (!Candidate->SubmitReviewed(Review,Error) || !FOGHistoricalReplayStorage::Save(*Candidate,Error)) return false;
    HistoricalCombatReplay=MoveTemp(Candidate); return true;
}
bool UOGGameCoreSubsystem::AdvanceHistoricalReplayOpponent(FString& Error)
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bSubmittingNativeAction || bSubmittingHistoricalReplay || bReleasingCanonicalRuntime ||
        !HistoricalCombatReplay || !Session || !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() ||
        (OwnedLuminousTurnBattle && OwnedLuminousTurnBattle->GetState().Status==EOGTurnBattleStatus::Running) ||
        !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=HistoricalCombatReplay->GetHistory().RulerId)
    { Error=TEXT("The historical exercise is no longer bound to this Ruler."); return false; }
    TGuardValue<bool> Guard(bSubmittingHistoricalReplay,true); TGuardValue<bool> NativeGuard(bSubmittingNativeAction,true);
    auto Candidate=MakeUnique<FOGHistoricalCombatReplay>(*HistoricalCombatReplay);
    if (!Candidate->AdvanceOpponent(Error) || !FOGHistoricalReplayStorage::Save(*Candidate,Error)) return false;
    HistoricalCombatReplay=MoveTemp(Candidate); return true;
}
bool UOGGameCoreSubsystem::PreviewCanonicalRematch(const FOGEntityId& History,FOGCanonicalRematchPreview& Out,FString& Error) const
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen() ||
        !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("Canonical recurrence requires your current Ruler and World."); return false; }
    return FOGCanonicalRematchService(*WorldStore).Preview(History,Session->BoundRulerId,GetCanonicalWorldTick(),Out,Error,GetOptionalPackageHost());
}
bool UOGGameCoreSubsystem::StartCanonicalRematch(const FOGEntityId& History,const FString& Confirmation,FString& Error)
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || bSubmittingNativeAction || bSubmittingHistoricalReplay ||
        PendingCanonicalRematchHistory.IsValid() || !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() ||
        !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("Canonical recurrence is waiting for the current World action."); return false; }
    FOGCanonicalRematchPreview Preview; const UOGNativeEncounterDefinition* Encounter=nullptr;
    TArray<FOGResolvedEncounterParticipant> Participants;
    if (!FOGCanonicalRematchService(*WorldStore).Prepare(History,Session->BoundRulerId,GetCanonicalWorldTick(),
        Preview,Encounter,Participants,Error,GetOptionalPackageHost())) return false;
    if (!Preview.bAvailable || Confirmation.IsEmpty() || !Preview.ConfirmationToken.Equals(Confirmation,ESearchCase::CaseSensitive) || !Encounter)
    { Error=Preview.UnavailableReason.IsEmpty()?TEXT("Review the current canonical rematch before entering it."):Preview.UnavailableReason; return false; }
    TGuardValue<FOGEntityId> Source(PendingCanonicalRematchHistory,History);
    TGuardValue<FString> Terms(PendingCanonicalRematchConfirmation,Confirmation);
    if (!StartOwnedNativeEncounter(*Encounter,Participants,Session->BoundRulerId,{},Error)) return false;
    if (OwnedLuminousTurnBattle)
    {
        const int32 Missing=UOGNativeEncounterReceiver::ReconnectParticipantBodies(GetWorld(),OwnedLuminousTurnBattle->GetState());
        if (Missing) NativeEncounterRecoveryStatus=FString::Printf(TEXT("Canonical rematch saved; %d participant bodies await their actual World presentation."),Missing);
    }
    HistoricalCombatReplay.Reset(); return true;
}
