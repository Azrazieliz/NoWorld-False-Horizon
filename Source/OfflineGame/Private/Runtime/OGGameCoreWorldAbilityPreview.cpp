#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGNativeBattlefieldSubsystem.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Misc/LexToString.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

bool UOGGameCoreSubsystem::PreviewOwnedWorldAbilityReplacement(
    const UOGWorldAbilityExecutionComponent& Runner,const FOGResolvedCombatAction& Replacement,FString& Error)
{
    Error.Reset();
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    auto* Store=WorldStore.Get();
    const auto* Battle=OwnedLuminousTurnBattle.Get();
    if (!IsInGameThread() || bSubmittingNativeAction || bEvaluatingCanonicalCombatTransaction || !bCoreReady ||
        bReleasingCanonicalRuntime || bNativeRecoveryAwaitingWorld || PendingNativeRecoveryRetry.Ruler.IsValid() ||
        !Store || !Store->IsOpen() || Store->IsWriteTransactionActive() || !Battle || !GetWorld() ||
        !CanonicalClock || !CanonicalClock->IsBoundToStore(*Store) || !ActiveCombatRulerId.IsValid() ||
        !LastNativeBattleReceipt.IsValid() || Battle->GetState().Status!=EOGTurnBattleStatus::Running ||
        Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::World || !Replacement.ActionId.IsValid() ||
        CommittedNativeActionIds.Contains(Replacement.ActionId))
    { Error=TEXT("World replacement preview requires its idle owning runtime and fresh staged request."); return false; }

    const auto BattleId=Battle->GetState().BattleId;
    const auto Receipt=LastNativeBattleReceipt;
    const auto Ruler=ActiveCombatRulerId;
    const int64 Tick=GetCanonicalWorldTick();
    const auto CastId=Runner.GetActiveCastId();
    const auto* Accepted=NativeWorldCastRequests.Find(CastId);
    FOGResolvedCombatAction CastRoot; FOGWorldAbilitySpecification CastSpec;
    TSet<int32> Completed; int64 StartedAt=0;
    const auto* Source=Battle->GetState().Units.FindByPredicate([&](const auto& Unit)
        {return Unit.UnitEntityId==Replacement.SourceUnitId;});
    const auto* Body=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BattleId,Replacement.SourceUnitId);
    const auto* Actions=Body?Body->FindComponentByClass<UOGWorldActionRuntimeComponent>():nullptr;
    if (!Source || !Body || Body!=Runner.GetOwner() || Runner.GetWorld()!=GetWorld() || Runner.Core.Get()!=this ||
        !Accepted || !CastId.IsValid() || Battle->GetUnitWorldCast(Replacement.SourceUnitId)!=CastId ||
        Accepted->SourceUnitId!=Replacement.SourceUnitId || !Runner.IsAcceptedBodyCurrent() ||
        !Runner.OwnsPendingStart(*Battle,Replacement) ||
        !Battle->ReadWorldCastRecovery(CastId,CastRoot,CastSpec,Completed,StartedAt) ||
        !FOGResolvedCombatAction::StaticStruct()->CompareScriptStruct(Accepted,&CastRoot,0) ||
        !FOGResolvedCombatAction::StaticStruct()->CompareScriptStruct(Accepted,&Runner.Root,0) ||
        !FOGWorldAbilitySpecification::StaticStruct()->CompareScriptStruct(&CastSpec,&Runner.Specification,0) ||
        !Actions || !Actions->IsCanonicalActionFor(BattleId,CastId) ||
        !Actions->CanCancelTo(Source->SkillSet.IsUltimate(Replacement.SkillId)?
            EOGActionCancelDestination::Ultimate:EOGActionCancelDestination::Skill))
    { Error=TEXT("World replacement preview lost its exact accepted cast, physical source or authored cancel window."); return false; }
    const auto AcceptedRequest=*Accepted;

    TGuardValue<bool> Submitting(bSubmittingNativeAction,true);
    FOGTurnBattle Candidate=*Battle;
    Candidate.BindFieldWitnesses(MakeCanonicalCombatFieldWitnessResolver());
    FOGNativeBattlefieldTransaction NativeFields;
    // Existing actor geometry is read at its pending placement. An absent or
    // newly requested field cannot run authored construction in a preview.
    if (!NativeFields.BeginReadOnlyPreview(*this,Candidate,Error)) return false;
    if (!Store->BeginRollbackOnlyTransaction(Error)) return false;

    // Every evaluation exit converges below through EndRollbackOnlyTransaction.
    // The same operation callbacks may use balanced nested savepoints, but this
    // actual Store prohibits committing or publishing the outer preview frame.
    const bool Allowed=[&]()
    {
        FOGCanonicalTransactionFrame Frame;
        FOGCanonicalReadStamp Stamp;
        if (!Store->TryGetActiveTransactionFrame(Frame) || Frame.Depth!=1 ||
            !Store->TryGetActiveTransactionReadStamp(Stamp) || Stamp.TransactionDepth!=Frame.Depth ||
            Stamp.DatabaseEpoch!=Frame.DatabaseEpoch)
        { Error=TEXT("World replacement preview has no exact rollback-only root transaction frame."); return false; }
        bool Found=false; FName Kind; FString Json; int64 Revision=0;
        if (!Store->TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(Ruler),
            Found,Kind,Json,Revision,Error)) return false;
        TSharedPtr<FJsonObject> Saved;
        FString Schema,State,Owner,SavedBattle,SavedReceipt,ExactTick; int64 SavedTick=-1;
        if (!Found || Kind!=TEXT("native_encounter_recovery") ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Saved) || !Saved ||
            !Saved->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native_encounter_recovery.v1") ||
            !Saved->TryGetStringField(TEXT("state"),State) || (State!=TEXT("available") && State!=TEXT("provider_required")) ||
            !Saved->TryGetStringField(TEXT("ruler_id"),Owner) || Owner!=Ruler.ToString() ||
            !Saved->TryGetStringField(TEXT("battle_id"),SavedBattle) || SavedBattle!=BattleId.ToString() ||
            !Saved->TryGetStringField(TEXT("receipt_id"),SavedReceipt) || SavedReceipt!=Receipt.ToString() ||
            !Saved->TryGetStringField(TEXT("world_tick_exact"),ExactTick) || !LexTryParseString(SavedTick,*ExactTick) ||
            ExactTick!=LexToString(SavedTick) || SavedTick<0 || SavedTick>Tick)
        { Error=TEXT("World replacement preview no longer owns the exact committed encounter frontier."); return false; }
        if (!ReconcileOwnedActionBaseline(Candidate,Error)) return false;
        const auto Before=Candidate.GetState();
        {
            TGuardValue<bool> Evaluating(bEvaluatingCanonicalCombatTransaction,true);
            TMap<FString,int32> Activations;
            TGuardValue<TMap<FString,int32>*> Budget(Candidate.NativeRootActivationBudget,&Activations);
            Candidate.LastNativeReactions.Reset();
            // Run the actual cancellation event and its admitted owner-action
            // reactions. Canonical requirements see their rollback-local writes.
            // Presence helpers also write only the Store; no body is moved here.
            const int64 BeforeObservation=Candidate.GetLog().GetNextSequence();
            if (!SettleNativeCombatFieldObservations(Candidate,Error)) return false;
            if (Candidate.GetLog().GetNextSequence()!=BeforeObservation)
            { Error=TEXT("Pending field observations must settle through their own canonical boundary before replacing this held cast."); return false; }
            if (!Candidate.CancelWorldAbility(CastId,Error) ||
                !SettleNativeCombatFieldObservations(Candidate,Error) ||
                !CommitWorldPartyPresenceTransfer(Before,Candidate.GetState(),Error) ||
                !CommitWorldCombatDeparturePresence(Before,Candidate.GetState(),Error) ||
                !Runner.OwnsPendingStart(Candidate,Replacement) ||
                !Candidate.CanBeginWorldAbility(Replacement,Error))
            { if (Error.IsEmpty()) Error=TEXT("Cancellation cannot admit this exact staged follow-up."); return false; }
        }
        FOGCanonicalTransactionFrame After;
        const auto* CurrentRequest=NativeWorldCastRequests.Find(CastId);
        if (WorldStore.Get()!=Store || !Store->IsOpen() || OwnedLuminousTurnBattle.Get()!=Battle ||
            Battle->GetState().BattleId!=BattleId || LastNativeBattleReceipt!=Receipt || ActiveCombatRulerId!=Ruler ||
            GetCanonicalWorldTick()!=Tick || !Store->TryGetActiveTransactionFrame(After) || After!=Frame ||
            !CurrentRequest || !FOGResolvedCombatAction::StaticStruct()->CompareScriptStruct(CurrentRequest,&AcceptedRequest,0) ||
            Runner.GetActiveCastId()!=CastId || !Runner.IsAcceptedBodyCurrent() ||
            UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BattleId,Replacement.SourceUnitId)!=Body ||
            !IsValid(Actions) || Body->FindComponentByClass<UOGWorldActionRuntimeComponent>()!=Actions ||
            !Actions->IsCanonicalActionFor(BattleId,CastId) ||
            !Actions->CanCancelTo(Source->SkillSet.IsUltimate(Replacement.SkillId)?
                EOGActionCancelDestination::Ultimate:EOGActionCancelDestination::Skill) ||
            !Runner.OwnsPendingStart(*Battle,Replacement))
        { Error=TEXT("World replacement preview lost its original transaction, request or source boundary."); return false; }
        return true;
    }();
    FString RollbackError;
    if (!Store->EndRollbackOnlyTransaction(RollbackError))
    {
        if (RollbackError.IsEmpty()) RollbackError=TEXT("The rollback-only World preview could not discard its transaction.");
        Error=Error.IsEmpty()?RollbackError:Error+TEXT(" ")+RollbackError;
        return false;
    }
    // Candidate, child receipts and field projections are discarded. Normal
    // cancellation/start acceptance still rechecks the then-current authority.
    return Allowed;
}
