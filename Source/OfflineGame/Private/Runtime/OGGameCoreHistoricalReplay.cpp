#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Engine/GameInstance.h"

bool UOGGameCoreSubsystem::ReadCombatHistory(TArray<FOGCombatHistoryView>& Out,FString& Error) const
{
    Out.Reset();
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen() ||
        !Session || !Session->IsBoundToStoredRuler())
    { Error=TEXT("Combat history requires your current Ruler and World."); return false; }
    return FOGCombatHistoryService(*WorldStore).List(Session->BoundRulerId,Out,Error);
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
    HistoricalCombatReplay=MoveTemp(Candidate); return true;
}
void UOGGameCoreSubsystem::CloseHistoricalCombatReplay()
{ if (IsInGameThread() && !bSubmittingHistoricalReplay) HistoricalCombatReplay.Reset(); }
bool UOGGameCoreSubsystem::SubmitHistoricalReplayCommand(const FOGEntityId& Source,const FOGContentId& Skill,
    const TArray<FOGEntityId>& Targets,FString& Error)
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || bSubmittingHistoricalReplay || bReleasingCanonicalRuntime || !HistoricalCombatReplay || !Session ||
        !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=HistoricalCombatReplay->GetHistory().RulerId)
    { Error=TEXT("The historical exercise is no longer bound to this Ruler."); return false; }
    TGuardValue<bool> Guard(bSubmittingHistoricalReplay,true);
    return HistoricalCombatReplay->Submit(Source,Skill,Targets,Error);
}
bool UOGGameCoreSubsystem::AdvanceHistoricalReplayOpponent(FString& Error)
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!IsInGameThread() || bSubmittingHistoricalReplay || bReleasingCanonicalRuntime || !HistoricalCombatReplay || !Session ||
        !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=HistoricalCombatReplay->GetHistory().RulerId)
    { Error=TEXT("The historical exercise is no longer bound to this Ruler."); return false; }
    TGuardValue<bool> Guard(bSubmittingHistoricalReplay,true);
    return HistoricalCombatReplay->AdvanceOpponent(Error);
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
    if (!Preview.bAvailable || Preview.ConfirmationToken!=Confirmation || !Encounter)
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
