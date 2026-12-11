#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGNativeBattlefieldSubsystem.h"
#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Engine/World.h"

bool UOGGameCoreSubsystem::ObserveOwnedNativeFields(FString& Error)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (bObservingNativeFields) return true;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen() ||
        WorldStore->IsWriteTransactionActive() || bNativeRecoveryAwaitingWorld)
    { Error=TEXT("Native field observation requires the settled original encounter and actual bodies."); return false; }
    if (!OwnedLuminousTurnBattle) return true;
    TArray<FOGNativeFieldInstance> Fields; OwnedLuminousTurnBattle->GetNativeFields(Fields);
    if (Fields.IsEmpty()) return true;
    TGuardValue<bool> Observing(bObservingNativeFields,true);
    TGuardValue<bool> Submitting(bSubmittingNativeAction,true);
    auto* Native=GetWorld()?GetWorld()->GetSubsystem<UOGNativeBattlefieldSubsystem>():nullptr;
    bool Changed=false;
    if (!Native || !Native->HasPendingObservations(*OwnedLuminousTurnBattle,Changed,Error))
    { if (Error.IsEmpty()) Error=TEXT("Actual field observations require their original native World projection."); return false; }
    if (!Changed) return true;
    // The operation is the recursion boundary in ExecuteWorldCombatMutation.
    // It advances no clock and accepts no proposed attack/contact action.
    return ExecuteWorldCombatMutation(TEXT("combat.native_fields_observed"),nullptr,INDEX_NONE,false,
        [](FOGTurnBattle&,FString&){return true;},Error);
}

bool UOGGameCoreSubsystem::IsNativeBoundaryReceiptSuccessor(const FOGEntityId& Ruler,const FOGEntityId& Battle,
    const FOGEntityId& Sponsor,const FOGEntityId& Frontier,FString& Error) const
{
    if (!WorldStore || !WorldStore->IsOpen() || !Ruler.IsValid() || !Battle.IsValid() || !Sponsor.IsValid() || !Frontier.IsValid())
    { Error=TEXT("A field observation requires its exact previous canonical combat receipt."); return false; }
    FOGEntityId Current=Frontier; TSet<FOGEntityId> Seen;
    int64 LatestTick=GetCanonicalWorldTick();
    while (Current!=Sponsor)
    {
        if (Seen.Contains(Current)) { Error=TEXT("Field observation ancestry cannot contain a receipt cycle."); return false; }
        Seen.Add(Current);
        bool Found=false; FOGWorldEvent Event; TSharedPtr<FJsonObject> Data;
        FString Previous,ObservedBattle,Before,After; double ModeBefore=-1,ModeAfter=-1,Status=-1; FGuid Id; int64 Milliseconds=-1;
        if (!WorldStore->TryReadWorldEvent(Current,Found,Event,Error)) return false;
        if (!Found || (Event.EventType!=TEXT("combat.native_fields_observed") && Event.EventType!=TEXT("combat.earned_kits_admitted")) || Event.PrimaryEntity!=Ruler ||
            !Event.RelatedEntities.Contains(Battle) || Event.WorldTick<0 || Event.WorldTick>LatestTick ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Data) || !Data ||
            !Data->TryGetStringField(TEXT("previous_combat_receipt_id"),Previous) ||
            !FGuid::ParseExact(Previous,EGuidFormats::DigitsWithHyphensLower,Id) || !Id.IsValid() ||
            !Data->TryGetStringField(TEXT("battle_id"),ObservedBattle) || ObservedBattle!=Battle.ToString() ||
            !Data->TryGetStringField(TEXT("world_milliseconds_before_exact"),Before) ||
            !Data->TryGetStringField(TEXT("world_milliseconds_after_exact"),After) || Before!=After ||
            !LexTryParseString(Milliseconds,*Before) || Milliseconds<0 || Before!=LexToString(Milliseconds) ||
            !Data->TryGetNumberField(TEXT("mode_before"),ModeBefore) || !Data->TryGetNumberField(TEXT("mode_after"),ModeAfter) ||
            ModeBefore!=ModeAfter || (ModeBefore!=static_cast<uint8>(EOGCombatExecutionMode::Turn) && ModeBefore!=static_cast<uint8>(EOGCombatExecutionMode::World)) ||
            !Data->TryGetNumberField(TEXT("battle_status_after"),Status) || Status!=static_cast<uint8>(EOGTurnBattleStatus::Running))
        { Error=TEXT("A phase sponsor can cross only exact field observations or earned kit admissions in the same running phase."); return false; }
        Current=FOGEntityId(Id); LatestTick=Event.WorldTick;
    }
    bool Found=false; FOGWorldEvent Original;
    if (!WorldStore->TryReadWorldEvent(Sponsor,Found,Original,Error)) return false;
    if (!Found || Original.PrimaryEntity!=Ruler || !Original.RelatedEntities.Contains(Battle) ||
        Original.WorldTick<0 || Original.WorldTick>LatestTick)
    { Error=TEXT("The original phase sponsor is absent from the field observation's canonical ancestry."); return false; }
    return true;
}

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
        if (!Candidate.ReconcileWorldProjectiles(Error) || !Candidate.RefreshNativeFields(Error) || !Candidate.ResolveNativeReactions(Error) ||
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
