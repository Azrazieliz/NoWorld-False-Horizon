#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGEarnedKitBoundaryPreparation.h"
#include "World/OGSovereigntyService.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Content/OGDefinitionLibrary.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGCombatIntentKnowledge.h"
#include "Combat/OGCombatVitalityService.h"
#include "Engine/GameInstance.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "Engine/World.h"
#include "World/OGStartingRegionPresentation.h"
#include "World/OGFactionWarService.h"
#include "World/OGEquipmentGameplayService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGCharacterWorldStateService.h"
#include "Combat/OGNativeBattlefieldSubsystem.h"

bool UOGGameCoreSubsystem::ExecuteWorldCombatMutation(FName Operation,
    const FOGResolvedCombatAction* Cause,int32 StepIndex,bool PublishRoot,
    TFunctionRef<bool(FOGTurnBattle&,FString&)> Execute,FString& Error,const FOGCombatPhaseTransitionWitness* PhaseWitness,
    const FNativeProjectileCommitEvidence* ProjectileEvidence)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!IsInGameThread() || !bSubmittingNativeAction || !OwnedLuminousTurnBattle ||
        !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive())
    { Error=TEXT("Canonical World combat requires its own live action transaction."); return false; }
    const bool ObservingFields=Operation==TEXT("combat.native_fields_observed");
    const bool SynchronizingKits=Operation==TEXT("combat.earned_kits_admitted");
    const bool ProjectileOperation=Operation==TEXT("combat.world_projectile_launched") ||
        Operation==TEXT("combat.world_projectile_contact") || Operation==TEXT("combat.world_projectile_retired");
    if (ProjectileOperation!=bool(ProjectileEvidence))
    { Error=TEXT("Exactly a native projectile mutation requires its privately issued physical evidence."); return false; }
    const auto Encounter=OwnedLuminousTurnBattle->GetState().BattleId;
    if (!ObservingFields)
    {
        if (!ObserveOwnedNativeFields(Error)) return false;
        if (!RequireNativeCombatHandoffReady(Error)) return false;
        if (!OwnedLuminousTurnBattle || OwnedLuminousTurnBattle->GetState().BattleId!=Encounter ||
            OwnedLuminousTurnBattle->GetState().Status!=EOGTurnBattleStatus::Running)
        {
            if ((Operation==TEXT("combat.world_clock_advanced") || SynchronizingKits) && OwnedLuminousTurnBattle &&
                OwnedLuminousTurnBattle->GetState().BattleId==Encounter &&
                OwnedLuminousTurnBattle->GetState().Status==EOGTurnBattleStatus::Completed) return true;
            Error=TEXT("The actual field observation ended this encounter before the requested action."); return false;
        }
    }
    const auto PreviousReceipt=LastNativeBattleReceipt;
    TArray<FOGWorldAbilityCastView> PreviouslyAcceptedCasts;
    if (ObservingFields || SynchronizingKits) OwnedLuminousTurnBattle->GetWorldCasts(PreviouslyAcceptedCasts);
    const int64 FirstSequence=OwnedLuminousTurnBattle->GetLog().GetNextSequence();
    FOGTurnBattle Candidate=*OwnedLuminousTurnBattle;
    FOGPreparedEarnedKitBoundary EarnedKits;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> EarnedConsumers;
    if (!ObservingFields && !PrepareOwnedEarnedKits(Candidate,EarnedKits,EarnedConsumers,Error)) return false;
    const bool bEarnedKitsChanged=Candidate.GetNativeAbilityRevision()!=OwnedLuminousTurnBattle->GetNativeAbilityRevision();
    const bool LaunchingProjectile=Operation==TEXT("combat.world_projectile_launched");
    const bool ReplacingConsumers=bEarnedKitsChanged || LaunchingProjectile;
    if (LaunchingProjectile && !bEarnedKitsChanged && !PinEncounterDefinitions(Candidate,EarnedConsumers,Error)) return false;
    // Preparation records the exact no-change source observation. A held cast,
    // physical contact or missing authored late-resource term remains deferred.
    // A live Rank change needs a durable native publication even if no
    // ability changed. Recheck under the same canonical stamp as kit sources.
    const auto RankChanged=[&]()
    {
        const auto& Original=OwnedLuminousTurnBattle->GetState().Units;
        const auto& Proposed=Candidate.GetState().Units;
        if (Original.Num()!=Proposed.Num()) return true;
        for (int32 I=0;I<Original.Num();++I)
            if (Original[I].UnitEntityId!=Proposed[I].UnitEntityId ||
                !FOGResolvedRankProjection::StaticStruct()->CompareScriptStruct(
                    &Original[I].RankProjection,&Proposed[I].RankProjection,0)) return true;
        return false;
    };
    if (SynchronizingKits && !bEarnedKitsChanged)
    {
        if (!Candidate.ReconcileCommittedRank(*WorldStore,GetCanonicalWorldTick(),Error)) return false;
        if (!RankChanged()) return true;
        LastEarnedKitAttempt.Reset();
    }
    FOGNativeBattlefieldTransaction NativeFields;
    if (!NativeFields.Begin(*this,Candidate,Error)) return false;
    if (!WorldStore->BeginTransaction(Error)) return false;
    auto Fail=[&](){FString Ignored; WorldStore->RollbackTransaction(Ignored); return false;};
    if (!ObservingFields && !FOGEarnedKitBoundaryPreparation::ValidateTransaction(*WorldStore,*OwnedLuminousTurnBattle,
        PreviousReceipt,GetCanonicalWorldTick(),EarnedKits,Error)) return Fail();
    if (ObservingFields || SynchronizingKits)
    {
        bool Found=false; FName Kind; FString Json,Owner,Battle,Receipt,Schema,SavedState; int64 Revision=0;
        TSharedPtr<FJsonObject> Saved;
        if (!PreviousReceipt.IsValid() ||
            !WorldStore->TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(ActiveCombatRulerId),Found,Kind,Json,Revision,Error) ||
            !Found || Kind!=TEXT("native_encounter_recovery") ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Saved) || !Saved ||
            !Saved->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native_encounter_recovery.v1") ||
            !Saved->TryGetStringField(TEXT("state"),SavedState) || (SavedState!=TEXT("available") && SavedState!=TEXT("provider_required")) ||
            !Saved->TryGetStringField(TEXT("ruler_id"),Owner) || Owner!=ActiveCombatRulerId.ToString() ||
            !Saved->TryGetStringField(TEXT("battle_id"),Battle) || Battle!=Encounter.ToString() ||
            !Saved->TryGetStringField(TEXT("receipt_id"),Receipt) || Receipt!=PreviousReceipt.ToString())
        { if (Error.IsEmpty()) Error=TEXT("Native boundary no longer owns the exact preceding encounter receipt."); return Fail(); }
    }
    if (!ReconcileOwnedActionBaseline(Candidate,Error)) return Fail();
    const auto Before=Candidate.GetState();
    TSharedPtr<FJsonObject> EquipmentUse;
    if (!FOGEquipmentGameplayService(*WorldStore,GetOptionalPackageHost()).CaptureUse(Before,GetCanonicalWorldTick(),EquipmentUse,Error)) return Fail();
    FOGCanonicalReadStamp Start;
    if (!WorldStore->TryGetActiveTransactionReadStamp(Start))
    { Error=TEXT("Cannot establish World action transaction authority."); return Fail(); }
    {
        TGuardValue<bool> Evaluation(bEvaluatingCanonicalCombatTransaction,true);
        TMap<FString,int32> Activations;
        TGuardValue<TMap<FString,int32>*> Budget(Candidate.NativeRootActivationBudget,&Activations);
        Candidate.LastNativeReactions.Reset();
        if (!SettleNativeCombatFieldObservations(Candidate,Error)) return Fail();
        auto ObservedReactions=MoveTemp(Candidate.LastNativeReactions); Candidate.LastNativeReactions.Reset();
        if (!Execute(Candidate,Error) || !SettleNativeCombatFieldObservations(Candidate,Error) ||
            !CommitWorldPartyPresenceTransfer(Before,Candidate.GetState(),Error) ||
            !CommitWorldCombatDeparturePresence(Before,Candidate.GetState(),Error)) return Fail();
        ObservedReactions.Append(MoveTemp(Candidate.LastNativeReactions)); Candidate.LastNativeReactions=MoveTemp(ObservedReactions);
    }
    if (!NativeFields.Prepare(Candidate,Error)) return Fail();
    if ((Operation==TEXT("combat.world_clock_advanced") || ObservingFields) &&
        !bEarnedKitsChanged && !RankChanged() &&
        Candidate.GetLog().GetNextSequence()==OwnedLuminousTurnBattle->GetLog().GetNextSequence() &&
        Candidate.GetState().Status==Before.Status)
    {
        // A cursor-only operation cannot hide a canonical write or publish a
        // new action. It needs no database event or presentation notification.
        FOGCanonicalReadStamp End;
        if (!WorldStore->TryGetActiveTransactionReadStamp(End) || End!=Start)
        { Error=TEXT("Cursor-only World advance unexpectedly changed canonical state."); return Fail(); }
        if (!WorldStore->CommitTransaction(Error)) return Fail();
        Candidate.LastNativeReactions=OwnedLuminousTurnBattle->GetLastNativeReactions();
        *OwnedLuminousTurnBattle=MoveTemp(Candidate);
        NativeFields.Commit(*OwnedLuminousTurnBattle);
        return true;
    }
    TArray<FOGWorldAbilityCastView> Casts; Candidate.GetWorldCasts(Casts);
    FOGWorldEvent Event;
    if (!FOGCombatActionJournal::BuildWorldRuntimeEvent(Before,Candidate.GetState(),Candidate.GetLastNativeReactions(),
        ActiveCombatRulerId,GetCanonicalWorldTick(),Operation,Cause,StepIndex,Casts,Event,Error,PhaseWitness)) return Fail();
    if (ProjectileEvidence)
    {
        const auto& P=ProjectileEvidence->Projectile;
        const auto* Source=Before.Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==P.SourceUnitId;});
        TSharedPtr<FJsonObject> Payload;
        if (!Cause || !Source || P.ProjectileId!=FOGTurnBattle::WorldProjectileId(Cause->ActionId,StepIndex,P.DeliveryIndex) ||
            P.CastId!=Cause->ActionId || P.SourceUnitId!=Cause->SourceUnitId || P.SkillId!=Cause->SkillId ||
            P.StepIndex!=StepIndex || !P.AcceptedVersion.IsValid() || P.AcceptedAbilityKey.IsEmpty() ||
            !ProjectileEvidence->PhysicalWitness ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload)
        { Error=TEXT("The projectile receipt lost its exact original source, step or issued native witness."); return Fail(); }
        const auto Controller=P.GetControllingOwner();
        if (!Before.Units.ContainsByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Controller;}))
        { Error=TEXT("The projectile receipt lost its current controlling participant."); return Fail(); }
        Payload->SetStringField(TEXT("controlling_owner_id"),Controller.ToString());
        Payload->SetStringField(TEXT("launch_payer_id"),P.SourceUnitId.ToString());
        Event.RelatedEntities.AddUnique(Controller);
        Payload->SetStringField(TEXT("source_identity_id"),Source->IdentityId.ToString());
        Payload->SetStringField(TEXT("source_version_id"),P.AcceptedVersion.ToString());
        Payload->SetStringField(TEXT("accepted_native_ability_key"),P.AcceptedAbilityKey);
        Payload->SetStringField(TEXT("resolution_json"),Cause->ResolutionJson);
        Payload->SetStringField(TEXT("projectile_id"),P.ProjectileId.ToString());
        Payload->SetNumberField(TEXT("delivery_index"),P.DeliveryIndex);
        Payload->SetStringField(TEXT("cast_id"),P.CastId.ToString());
        Payload->SetStringField(TEXT("launch_sequence_exact"),LexToString(P.LaunchSequence));
        Payload->SetObjectField(TEXT("native_projectile"),ProjectileEvidence->PhysicalWitness);
        if (Operation==TEXT("combat.world_projectile_launched"))
        {
            if (!ProjectileEvidence->EquipmentUse)
            { Error=TEXT("The projectile launch lost its exact original equipment-use capture."); return Fail(); }
            Payload->SetObjectField(TEXT("projectile_equipment_use"),ProjectileEvidence->EquipmentUse);
        }
        Event.RelatedEntities.AddUnique(P.ProjectileId);
        if (!FJsonSerializer::Serialize(Payload.ToSharedRef(),TJsonWriterFactory<>::Create(&Event.PayloadJson))) return Fail();
    }
    if (ObservingFields || SynchronizingKits)
    {
        TSharedPtr<FJsonObject> Payload;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload) return Fail();
        Payload->SetStringField(TEXT("previous_combat_receipt_id"),PreviousReceipt.ToString());
        if (!FJsonSerializer::Serialize(Payload.ToSharedRef(),TJsonWriterFactory<>::Create(&Event.PayloadJson))) return Fail();
    }
    FOGNativeBattleOutcome Outcome;
    const bool bCanObserveContact=(Operation==TEXT("combat.world_impact_resolved") ||
        (Operation==TEXT("combat.world_projectile_contact") && ProjectileEvidence && ProjectileEvidence->bAcceptedBodyContact &&
         ProjectileEvidence->Projectile.OwnershipTransfers.IsEmpty())) &&
        Cause && !Cause->TargetUnitIds.IsEmpty();
    if (!AttachCanonicalCombatEvidence(Candidate,FirstSequence,Event,Error) ||
        !AttachEarnedKitAdmissionEvidence(EarnedKits,Event,Error) ||
        (Operation!=TEXT("combat.world_mode_changed") && !AttachAuthoredPhaseRequest(Candidate,FirstSequence,Event,Error)) ||
        !WorldStore->AppendWorldEvent(Event,Error)) return Fail();
    if (LaunchingProjectile)
    {
        TArray<FOGDefinitionReference> Sources;
        if (!FOGEquipmentGameplayService(*WorldStore,GetOptionalPackageHost()).CollectProjectileUseSources(
            ProjectileEvidence->EquipmentUse,GetCanonicalWorldTick(),Sources,Error)) return Fail();
        auto* Library=UOGDefinitionLibrary::Get(); TSet<FString> Pinned;
        for (const auto& Consumer:EarnedConsumers)
        {
            if (!Consumer) { Error=TEXT("Prepared projectile source closure lost a prior encounter consumer."); return Fail(); }
            for (const auto& Source:Consumer->GetDefinitionSources()) Pinned.Add(Source);
        }
        for (const auto& Ref:Sources)
        {
            auto* Definition=Library?Cast<UOGReusableDefinition>(Library->Resolve(Ref.System,Ref.Id)):nullptr;
            TUniquePtr<FOGDefinitionConsumerLease> Consumer; TSharedPtr<FJsonObject> Provenance;
            if (!Definition || !FOGStrategicRuleExecution::CaptureDefinitionProvenance(*WorldStore,*Definition,
                GetOptionalPackageHost(),Provenance,Error,&Consumer) || !Consumer)
            { if (Error.IsEmpty()) Error=TEXT("The projectile's exact launch equipment source cannot remain resident."); return Fail(); }
            const auto& Descriptors=Consumer->GetDefinitionSources(); bool AlreadyPinned=!Descriptors.IsEmpty();
            for (const auto& Descriptor:Descriptors) if (!Pinned.Contains(Descriptor)) { AlreadyPinned=false; break; }
            if (AlreadyPinned) continue;
            for (const auto& Descriptor:Descriptors) Pinned.Add(Descriptor);
            EarnedConsumers.Add(MoveTemp(Consumer));
        }
    }
    if (!FOGEquipmentGameplayService(*WorldStore,GetOptionalPackageHost()).CommitUse(EquipmentUse,Event,Error) ||
        ((Operation==TEXT("combat.world_impact_resolved") || Operation==TEXT("combat.world_clock_advanced") || ProjectileOperation || ObservingFields || SynchronizingKits) &&
         !FOGFactionWarService(*WorldStore).ObservePhysicalCombatReceipt(Event.EventId,Event.WorldTick,Error)) ||
        !FOGCombatVitalityService(*WorldStore).Commit(Before,Candidate.GetState(),ActiveCombatRulerId,Event,Error) ||
        (bCanObserveContact &&
         !OGCombatIntentKnowledge::RecordObservedAction(*WorldStore,Before,ActiveCombatRulerId,*Cause,Event,Error)) ||
        (Candidate.GetState().Status==EOGTurnBattleStatus::Completed &&
         !FOGCombatRewardService(*WorldStore).ApplyCommittedVictory(Candidate.GetState(),ActiveCombatRulerId,Event,Outcome,Error)) ||
        !PersistNativeEncounter(Candidate,ActiveCombatRulerId,Event,Cause,false,Error,
            ReplacingConsumers?&EarnedConsumers:nullptr) ||
        !WorldStore->CommitTransaction(Error)) return Fail();
    *OwnedLuminousTurnBattle=MoveTemp(Candidate); LastNativeBattleOutcome=MoveTemp(Outcome); LastNativeBattleReceipt=Event.EventId;
    if (ReplacingConsumers) ActiveEncounterDefinitionConsumers=MoveTemp(EarnedConsumers);
    const auto State=OwnedLuminousTurnBattle->GetState(); const auto Reactions=OwnedLuminousTurnBattle->GetLastNativeReactions();
    // Reaction use may itself earn another grant after preparation. Observe it
    // on the next boundary instead of caching it as an already admitted source.
    if (SynchronizingKits && Reactions.IsEmpty()) RememberOwnedEarnedKitAttempt(EarnedKits);
    else if (SynchronizingKits) LastEarnedKitAttempt.Reset();
    SetCommittedNativeCombatProvenance(Event,State,Cause);
    if (Operation!=TEXT("combat.world_mode_changed")) QueueCommittedAuthoredPhaseRequest(Event);
    if (Operation==TEXT("combat.world_cast_started") && Cause) CommittedNativeActionIds.Add(Cause->ActionId);
    for (const auto& R:Reactions) if (R.bExecuted) CommittedNativeActionIds.Add(R.Action.ActionId);
    for (auto It=NativeWorldCastRequests.CreateIterator();It;++It)
    {
        FOGWorldAbilityCastView View;
        if (!OwnedLuminousTurnBattle->ReadWorldCast(It.Key(),View) && ((!ObservingFields && !SynchronizingKits) ||
            PreviouslyAcceptedCasts.ContainsByPredicate([&](const auto& Cast){return Cast.CastId==It.Key();}))) It.RemoveCurrent();
    }
    if (!LastNativeBattleOutcome.RewardEventIds.IsEmpty())
        if (auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
            Session && Session->BoundRulerId==ActiveCombatRulerId)
        { FString Warning; if (!Session->RefreshCanonicalProjections(Warning)) UE_LOG(LogTemp,Warning,TEXT("World rewards saved; view refresh failed: %s"),*Warning); }
    TArray<FOGResolvedCombatAction> Notifications;
    if (Cause && PublishRoot) Notifications.Add(*Cause);
    for (const auto& R:Reactions) if (R.bExecuted) Notifications.Add(R.Action);
    QueueNativeCombatPublication(Event,MoveTemp(Notifications),&NativeFields,true,
        ProjectileEvidence?&ProjectileEvidence->PerfectDodgeBodies:nullptr);
    return true;
}
bool UOGGameCoreSubsystem::FindCommittedAuthoredPhaseRequest(const FOGTurnBattle& Battle,
    const FOGEntityId& Receipt,int64 FirstSequence,FAuthoredPhaseRequest& Request) const
{
    const auto& State=Battle.GetState();
    if (!Receipt.IsValid() || State.Status!=EOGTurnBattleStatus::Running ||
        FirstSequence<0 || FirstSequence>=Battle.GetLog().GetNextSequence()) return false;
    const auto* Library=UOGDefinitionLibrary::Get();
    const auto* Plan=Library && State.EncounterDefinitionId.IsValid()?
        Cast<UOGNativeEncounterDefinition>(Library->Resolve(TEXT("encounter"),State.EncounterDefinitionId)):nullptr;
    if (!Plan) return false;
    TOptional<FAuthoredPhaseRequest> Out;
    for (const auto& Edge:Plan->CombatPhaseEdges)
    {
        if (!Edge.bRequestOnNamedSkillCompletion) continue;
        EOGCombatExecutionMode Target;
        FOGCombatPhaseTransitionWitness Witness;
        FString Ignored;
        if (!ResolveOwnedCombatPhaseEdge(Battle,Edge.EdgeId,Target,Ignored,&Witness) ||
            Witness.BossCompletionSequence<FirstSequence ||
            Witness.BossCompletionSequence>=Battle.GetLog().GetNextSequence()) continue;
        if (Out.IsSet()) return false; // No priority is implied by content or iteration order.
        Out=FAuthoredPhaseRequest{State.BattleId,Receipt,Witness.BossUnitId,Witness.EdgeId,Witness.CompletedSkillId,
            FirstSequence,Witness.BossCompletionSequence,Witness.PreviousPhaseStartSequence};
    }
    if (!Out.IsSet()) return false;
    Request=Out.GetValue();
    return true;
}

bool UOGGameCoreSubsystem::AttachAuthoredPhaseRequest(const FOGTurnBattle& Candidate,
    int64 FirstSequence,FOGWorldEvent& Event,FString& Error) const
{
    FAuthoredPhaseRequest Request;
    bool CarriedSponsor=false;
    if (!FindCommittedAuthoredPhaseRequest(Candidate,Event.EventId,FirstSequence,Request))
    {
        if ((Event.EventType!=TEXT("combat.native_fields_observed") && Event.EventType!=TEXT("combat.earned_kits_admitted")) ||
            !PendingAuthoredPhaseRequest.IsSet()) return true;
        const auto& Previous=PendingAuthoredPhaseRequest.GetValue(); FAuthoredPhaseRequest Exact;
        if (!IsNativeBoundaryReceiptSuccessor(ActiveCombatRulerId,Previous.Battle,Previous.Receipt,LastNativeBattleReceipt,Error)) return false;
        if (!FindCommittedAuthoredPhaseRequest(Candidate,Previous.Receipt,Previous.FirstSequence,Exact) ||
            Exact.Battle!=Previous.Battle || Exact.Edge!=Previous.Edge || Exact.Boss!=Previous.Boss ||
            Exact.Skill!=Previous.Skill || Exact.Completion!=Previous.Completion || Exact.Phase!=Previous.Phase)
        { Error.Reset(); return true; } // Real field consequences may end the sponsor's eligibility.
        Request=Previous; CarriedSponsor=true;
    }
    TSharedPtr<FJsonObject> Payload;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload ||
        Payload->HasField(TEXT("pending_authored_phase_request")))
    { Error=TEXT("Cannot attach an explicit authored phase request to its sponsor."); return false; }
    auto Proof=MakeShared<FJsonObject>();
    if (CarriedSponsor) Proof->SetStringField(TEXT("sponsor_receipt_id"),Request.Receipt.ToString());
    Proof->SetStringField(TEXT("edge_id"),Request.Edge.ToString());
    Proof->SetStringField(TEXT("boss_unit_id"),Request.Boss.ToString());
    Proof->SetStringField(TEXT("skill_id"),Request.Skill.ToString());
    Proof->SetStringField(TEXT("first_sequence_exact"),LexToString(Request.FirstSequence));
    Proof->SetStringField(TEXT("completion_sequence_exact"),LexToString(Request.Completion));
    Proof->SetStringField(TEXT("phase_sequence_exact"),LexToString(Request.Phase));
    Payload->SetObjectField(TEXT("pending_authored_phase_request"),Proof);
    Event.RelatedEntities.AddUnique(Request.Boss);
    if (!FJsonSerializer::Serialize(Payload.ToSharedRef(),TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error=TEXT("Cannot serialize the exact authored phase request."); return false; }
    return true;
}

bool UOGGameCoreSubsystem::ReadAuthoredPhaseRequest(const FOGTurnBattle& Battle,
    const FOGWorldEvent& Event,TOptional<FAuthoredPhaseRequest>& Request,FString& Error) const
{
    Request.Reset();
    TSharedPtr<FJsonObject> Payload;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload)
    { Error=TEXT("Cannot read the canonical authored phase sponsor."); return false; }
    if (!Payload->HasField(TEXT("pending_authored_phase_request"))) return true;
    const TSharedPtr<FJsonObject>* Proof=nullptr;
    auto IsExact=[](const FJsonObject& Object,const TCHAR* Key,const FString& Expected)
    { FString Value; return Object.TryGetStringField(Key,Value) && Value==Expected; };
    FString FirstText; int64 First=-1;
    FAuthoredPhaseRequest Exact;
    if (!Payload->TryGetObjectField(TEXT("pending_authored_phase_request"),Proof) || !Proof || !*Proof ||
        !(*Proof)->TryGetStringField(TEXT("first_sequence_exact"),FirstText) ||
        !LexTryParseString(First,*FirstText) || FirstText!=LexToString(First))
    { Error=TEXT("Authored phase request has no exact original completion interval."); return false; }
    FOGEntityId Sponsor=Event.EventId;
    if ((*Proof)->HasField(TEXT("sponsor_receipt_id")))
    {
        FString Text; FGuid Id;
        if ((Event.EventType!=TEXT("combat.native_fields_observed") && Event.EventType!=TEXT("combat.earned_kits_admitted")) ||
            !(*Proof)->TryGetStringField(TEXT("sponsor_receipt_id"),Text) ||
            !FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphensLower,Id) || !Id.IsValid())
        { Error=TEXT("Only a field observation or earned kit admission can retain an exact earlier phase sponsor."); return false; }
        Sponsor=FOGEntityId(Id);
        if (Sponsor==Event.EventId) { Error=TEXT("A carried phase sponsor must precede its field observation."); return false; }
        if (!IsNativeBoundaryReceiptSuccessor(Event.PrimaryEntity,Battle.GetState().BattleId,Sponsor,Event.EventId,Error)) return false;
    }
    if (!FindCommittedAuthoredPhaseRequest(Battle,Sponsor,First,Exact) || !Event.RelatedEntities.Contains(Exact.Boss) ||
        !IsExact(**Proof,TEXT("edge_id"),Exact.Edge.ToString()) ||
        !IsExact(**Proof,TEXT("boss_unit_id"),Exact.Boss.ToString()) ||
        !IsExact(**Proof,TEXT("skill_id"),Exact.Skill.ToString()) ||
        !IsExact(**Proof,TEXT("completion_sequence_exact"),LexToString(Exact.Completion)) ||
        !IsExact(**Proof,TEXT("phase_sequence_exact"),LexToString(Exact.Phase)))
    { Error=TEXT("Authored phase request does not match the exact canonical sponsor and current phase."); return false; }
    Request=Exact;
    return true;
}

void UOGGameCoreSubsystem::QueueCommittedAuthoredPhaseRequest(const FOGWorldEvent& Event)
{
    PendingAuthoredPhaseRequest.Reset();
    FString Ignored;
    if (OwnedLuminousTurnBattle && LastNativeBattleReceipt==Event.EventId)
        ReadAuthoredPhaseRequest(*OwnedLuminousTurnBattle,Event,PendingAuthoredPhaseRequest,Ignored);
}

FOGEntityId UOGGameCoreSubsystem::AuthoredPhaseClaimId(const FOGEntityId& Sponsor)
{
    FGuid ClaimId;
    FGuid::ParseExact(FMD5::HashAnsiString(*(TEXT("combat.authored_phase_request_claimed|")+Sponsor.ToString())),
        EGuidFormats::Digits,ClaimId);
    return FOGEntityId(ClaimId);
}

bool UOGGameCoreSubsystem::TryClaimAuthoredPhaseRequest(const FAuthoredPhaseRequest& Request,FString& Error)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!OwnedLuminousTurnBattle ||
        OwnedLuminousTurnBattle->GetState().BattleId!=Request.Battle ||
        !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive()) return false;
    if (!IsNativeBoundaryReceiptSuccessor(ActiveCombatRulerId,Request.Battle,Request.Receipt,LastNativeBattleReceipt,Error)) return false;
    TGuardValue<bool> Guard(bSubmittingNativeAction,true);
    if (!WorldStore->BeginTransaction(Error)) return false;
    auto Rollback=[&](){FString Ignored; WorldStore->RollbackTransaction(Ignored); return false;};
    if (!VerifyAuthoredPhaseSponsorFrontier(Request,Error)) return Rollback();
    bool bFound=false;
    FOGWorldEvent Sponsor;
    TOptional<FAuthoredPhaseRequest> Exact;
    if (!WorldStore->TryReadWorldEvent(Request.Receipt,bFound,Sponsor,Error) || !bFound ||
        Sponsor.PrimaryEntity!=ActiveCombatRulerId || !Sponsor.RelatedEntities.Contains(Request.Battle) ||
        !ReadAuthoredPhaseRequest(*OwnedLuminousTurnBattle,Sponsor,Exact,Error) || !Exact.IsSet() ||
        Exact->Edge!=Request.Edge || Exact->Boss!=Request.Boss || Exact->Skill!=Request.Skill ||
        Exact->FirstSequence!=Request.FirstSequence || Exact->Completion!=Request.Completion || Exact->Phase!=Request.Phase)
        return Rollback();

    FOGWorldEvent Claim;
    Claim.EventId=AuthoredPhaseClaimId(Request.Receipt);
    if (!Claim.EventId.IsValid()) return Rollback();
    FOGWorldEvent Previous;
    if (!WorldStore->TryReadWorldEvent(Claim.EventId,bFound,Previous,Error) || bFound) return Rollback();
    Claim.EventType=TEXT("combat.authored_phase_request_claimed");
    Claim.WorldTick=GetCanonicalWorldTick();
    if (Claim.WorldTick<Sponsor.WorldTick) return Rollback();
    Claim.PrimaryEntity=ActiveCombatRulerId;
    Claim.RelatedEntities={Request.Battle,Request.Boss};
    auto Payload=MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("sponsor_receipt_id"),Request.Receipt.ToString());
    Payload->SetStringField(TEXT("edge_id"),Request.Edge.ToString());
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Claim.PayloadJson)) ||
        !WorldStore->AppendWorldEvent(Claim,Error) || !WorldStore->CommitTransaction(Error)) return Rollback();
    return true;
}

// The canonical claim is a consumed attempt, not a phase receipt. A failed
// check or a crash after the claim never retries, even if no transition committed.
void UOGGameCoreSubsystem::DispatchCommittedAuthoredPhaseRequest()
{
    if (IsNativeCombatHandoffPending()) return;
    if (!PendingAuthoredPhaseRequest.IsSet()) return;
    const auto Request=PendingAuthoredPhaseRequest.GetValue();
    PendingAuthoredPhaseRequest.Reset();
    FString Ignored;
    if (TryClaimAuthoredPhaseRequest(Request,Ignored))
        SetOwnedCombatExecutionModeInternal(Request.Edge,&Request,Ignored);
}

bool UOGGameCoreSubsystem::SetOwnedCombatExecutionMode(const FOGContentId& PhaseEdgeId,FString& Error)
{
    return SetOwnedCombatExecutionModeInternal(PhaseEdgeId,nullptr,Error);
}
bool UOGGameCoreSubsystem::SetOwnedCombatExecutionModeInternal(const FOGContentId& PhaseEdgeId,
    const FAuthoredPhaseRequest* Request,FString& Error)
{
    Error.Reset();
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime || !OwnedLuminousTurnBattle)
    { Error=TEXT("No live canonical encounter is available."); return false; }
    if (bNativeRecoveryAwaitingWorld) { Error=TEXT("Recovered World encounter is reconnecting its native bodies."); return false; }
    const auto StillAuthorized=[&](const FOGTurnBattle& Battle)
    {
        if (!Request) return true;
        FAuthoredPhaseRequest Current;
        return IsNativeBoundaryReceiptSuccessor(ActiveCombatRulerId,Request->Battle,Request->Receipt,LastNativeBattleReceipt,Error) &&
            FindCommittedAuthoredPhaseRequest(Battle,Request->Receipt,Request->FirstSequence,Current) &&
            Current.Battle==Request->Battle && Current.Edge==Request->Edge && Current.Boss==Request->Boss &&
            Current.Skill==Request->Skill && Current.Completion==Request->Completion && Current.Phase==Request->Phase;
    };
    if (!StillAuthorized(*OwnedLuminousTurnBattle))
    { Error=TEXT("Authored phase request no longer owns its original committed completion."); return false; }
    EOGCombatExecutionMode RequestedMode;
    if (!ResolveOwnedCombatPhaseEdge(*OwnedLuminousTurnBattle,PhaseEdgeId,RequestedMode,Error)) return false;
    const auto Encounter=OwnedLuminousTurnBattle->GetState().BattleId;
    if (OwnedLuminousTurnBattle->GetState().ExecutionMode==EOGCombatExecutionMode::World)
    {
        if (!AdvanceOwnedWorldCombatTime(Error)) return false;
        // The clock can commit reactions, release the fight, or leave
        // bounded catch-up still owing complete gameplay milliseconds.
        if (!OwnedLuminousTurnBattle || OwnedLuminousTurnBattle->GetState().BattleId!=Encounter ||
            OwnedLuminousTurnBattle->GetState().ExecutionMode!=EOGCombatExecutionMode::World ||
            OwnedLuminousTurnBattle->GetState().Status!=EOGTurnBattleStatus::Running)
        { Error=TEXT("The original World phase ended while settling its gameplay clock."); return false; }
    }
    if (!StillAuthorized(*OwnedLuminousTurnBattle))
    { Error=TEXT("Authored phase request lost its original receipt while settling the clock."); return false; }
    if (!CanSetOwnedCombatExecutionMode(PhaseEdgeId,Error)) return false;
    TGuardValue<bool> Guard(bSubmittingNativeAction,true);
    FOGCombatPhaseTransitionWitness PhaseWitness;
    if (!ExecuteWorldCombatMutation(TEXT("combat.world_mode_changed"),nullptr,INDEX_NONE,false,
        [&](FOGTurnBattle& Candidate,FString& E)
        {
            EOGCombatExecutionMode Target;
            if (Request && !VerifyAuthoredPhaseSponsorFrontier(*Request,E)) return false;
            if (!StillAuthorized(Candidate))
            { E=TEXT("Authored phase request changed inside the canonical transaction."); return false; }
            if (!ResolveOwnedCombatPhaseEdge(Candidate,PhaseEdgeId,Target,E,&PhaseWitness)) return false;
            PhaseWitness.bRequestedByNamedSkillCompletion=Request!=nullptr;
            if (Request)
            {
                PhaseWitness.RequestReceiptId=Request->Receipt;
                PhaseWitness.RequestFirstSequence=Request->FirstSequence;
            }
            if (Target!=RequestedMode) { E=TEXT("Authored transition changed before commit."); return false; }
            if (!Candidate.SetExecutionMode(Target,E)) return false;
            PhaseWitness.NextPhaseStartSequence=Candidate.NativePhaseStartSequence;
            return true;
        },Error,&PhaseWitness)) return false;
    LastWorldCombatSeconds=-1; WorldCombatFractionalMilliseconds=0; return true;
}
bool UOGGameCoreSubsystem::BeginOwnedWorldAbility(const UOGWorldAbilityExecutionComponent& Runner,
    const FOGResolvedCombatAction& Root,FString& Error)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (bNativeRecoveryAwaitingWorld) { Error=TEXT("Recovered World encounter is reconnecting its native bodies."); return false; }
    Error.Reset(); if (!AdvanceOwnedWorldCombatTime(Error)) return false;
    if (WorldCombatFractionalMilliseconds>=1.0)
    { Error=TEXT("Settle outstanding whole World milliseconds before starting a new cast."); return false; }
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime || !OwnedLuminousTurnBattle ||
        !Root.ActionId.IsValid() || CommittedNativeActionIds.Contains(Root.ActionId))
    { Error=TEXT("World cast requires a fresh request and its actual bound native actor."); return false; }
    const auto* SourceBody=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),
        OwnedLuminousTurnBattle->GetState().BattleId,Root.SourceUnitId);
    if (!SourceBody || SourceBody!=Runner.GetOwner() || Runner.GetWorld()!=GetWorld() ||
        !Runner.OwnsPendingStart(*OwnedLuminousTurnBattle,Root))
    { Error=TEXT("World cast lost its exact source, controller or admitted staging before acceptance."); return false; }
    TGuardValue<bool> Guard(bSubmittingNativeAction,true);
    // Keep immutable request context available before source-motion callbacks are published.
    NativeWorldCastRequests.Add(Root.ActionId,Root);
    if (!ExecuteWorldCombatMutation(TEXT("combat.world_cast_started"),&Root,INDEX_NONE,true,
        [&](FOGTurnBattle& Candidate,FString& E)
        {
            if (!IsValid(&Runner) || Runner.GetWorld()!=GetWorld() ||
                UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),Candidate.GetState().BattleId,Root.SourceUnitId)!=Runner.GetOwner() ||
                !Runner.OwnsPendingStart(Candidate,Root))
            { E=TEXT("Field observations invalidated the exact staged World source body or cast request."); return false; }
            return Candidate.BeginWorldAbility(Root,E);
        },Error))
    { NativeWorldCastRequests.Remove(Root.ActionId); return false; }
    return true;
}
bool UOGGameCoreSubsystem::ApplyOwnedWorldAbilityStep(const UOGWorldAbilityExecutionComponent& Runner,
    const FOGEntityId& CastId,int32 Step,const TArray<FOGWorldPhysicalContact>& Contacts,FString& Error)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (bNativeRecoveryAwaitingWorld) { Error=TEXT("Recovered World encounter is reconnecting its native bodies."); return false; }
    Error.Reset(); if (!AdvanceOwnedWorldCombatTime(Error)) return false;
    const auto* Request=NativeWorldCastRequests.Find(CastId);
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime || !OwnedLuminousTurnBattle || !Request)
    { Error=TEXT("Native World impact has no accepted live cast."); return false; }
    // Clock advancement may publish reactions and replace a streamed body.
    // Reconfirm the exact physical requester against the accepted cast now,
    // before deducing contact targets or starting a durable World mutation.
    const auto Battle=OwnedLuminousTurnBattle->GetState().BattleId;
    const auto* SourceBody=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),Battle,Request->SourceUnitId);
    if (!SourceBody || Runner.GetOwner()!=SourceBody || Runner.GetWorld()!=GetWorld() ||
        !Runner.OwnsAcceptedImpact(Battle,*Request,Step))
    { Error=TEXT("Native World impact lost its accepted physical source and cast step."); return false; }
    TGuardValue<bool> Guard(bSubmittingNativeAction,true); auto Cause=*Request;
    TArray<FOGEntityId> Physical,Eligible;
    TMap<FOGEntityId,TWeakObjectPtr<AActor>> ImpactBodies;
    for (const auto& Contact:Contacts)
    {
        auto* Actual=Contact.Body.Get();
        if (Actual && Actual->GetWorld()==GetWorld() &&
            UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),Battle,Contact.UnitId)==Actual)
        {
            Physical.AddUnique(Contact.UnitId);
            ImpactBodies.Add(Contact.UnitId,Contact.Body);
        }
    }
    if (!OwnedLuminousTurnBattle->FilterWorldContacts(Cause,Physical,Eligible,Error)) return false;
    TArray<TWeakObjectPtr<AOGWorldPrototypeCharacter>> Dodged;
    const auto& State=OwnedLuminousTurnBattle->GetState();
    const auto* Source=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Cause.SourceUnitId;});
    if (Source && OwnedLuminousTurnBattle->IsWorldDamagingStep(*Source,Cause.SkillId,Step))
        Eligible.RemoveAll([&](const auto& Id)
        {
            const auto* Unit=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Id;});
            auto* Body=Cast<AOGWorldPrototypeCharacter>(ImpactBodies.FindRef(Id).Get());
            if (Unit && Unit->TeamIndex!=Source->TeamIndex && Body && Body->IsDodgeInvulnerable())
            { Dodged.Add(Body); return true; }
            return false;
        });
    Cause.TargetUnitIds=Eligible;
    if (!ExecuteWorldCombatMutation(TEXT("combat.world_impact_resolved"),&Cause,Step,false,
        [&](FOGTurnBattle& Candidate,FString& E)
        {
            if (!IsValid(&Runner) || Runner.GetWorld()!=GetWorld() ||
                UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),Battle,Cause.SourceUnitId)!=Runner.GetOwner() ||
                !Runner.OwnsAcceptedImpact(Battle,Cause,Step))
            { E=TEXT("Field observations invalidated the accepted physical World impact source."); return false; }
            for (const auto& Id:Eligible)
                if (!ImpactBodies.FindRef(Id).IsValid() ||
                    UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),Battle,Id)!=ImpactBodies.FindRef(Id).Get())
                { E=TEXT("A field consequence replaced the actual contacted body before impact settlement."); return false; }
            return Candidate.ApplyWorldAbilityStep(CastId,Step,Eligible,E);
        },Error)) return false;
    for (const auto& Body:Dodged) if (Body.IsValid()) Body->NotifyPerfectDodge();
    return true;
}
bool UOGGameCoreSubsystem::CancelOwnedWorldAbility(const FOGEntityId& CastId,FString& Error)
{
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (bNativeRecoveryAwaitingWorld) { Error=TEXT("Recovered World encounter is reconnecting its native bodies."); return false; }
    Error.Reset();
    const auto* Request=NativeWorldCastRequests.Find(CastId);
    if (!Request) return true;
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime || !OwnedLuminousTurnBattle)
    { Error=TEXT("World cast cancellation has no live runtime."); return false; }
    TGuardValue<bool> Guard(bSubmittingNativeAction,true); const auto Cause=*Request;
    return ExecuteWorldCombatMutation(TEXT("combat.world_cast_cancelled"),&Cause,INDEX_NONE,false,
        [&](FOGTurnBattle& Candidate,FString& E){return Candidate.CancelWorldAbility(CastId,E);},Error);
}
bool UOGGameCoreSubsystem::AdvanceOwnedWorldCombatTime(FString& Error)
{
    Error.Reset();
    if (ApplicationLifecycle.IsSuspended()) return true;
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!bCoreReady || bReleasingCanonicalRuntime || !OwnedLuminousTurnBattle ||
        OwnedLuminousTurnBattle->GetState().ExecutionMode!=EOGCombatExecutionMode::World ||
        OwnedLuminousTurnBattle->GetState().Status!=EOGTurnBattleStatus::Running) return true;
    auto* World=GetWorld();
    if (!IsInGameThread() || bSubmittingNativeAction || !World || !World->IsGameWorld()) return true;
    const double Now=World->GetTimeSeconds();
    if (WorldCombatClockWorld.Get()!=World || LastWorldCombatSeconds<0 || Now<LastWorldCombatSeconds || World->IsPaused())
    { WorldCombatClockWorld=World; LastWorldCombatSeconds=Now; return true; }
    const double Delta=(Now-LastWorldCombatSeconds)*1000.0+WorldCombatFractionalMilliseconds;
    if (!FMath::IsFinite(Delta) || Delta<0 || Delta>=static_cast<double>(MAX_int64))
    { Error=TEXT("World gameplay clock delta is invalid."); return false; }
    const int64 Whole=static_cast<int64>(Delta);
    if (!Whole) return true;
    if (bNativeRecoveryAwaitingWorld)
    { Error=TEXT("Recovered World encounter waits for native bodies and cast runners."); return false; }
    TArray<FOGEntityId> MissingBodies;
    for (const auto& Entry:NativeWorldCastRequests)
    {
        const auto* Actor=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(World,OwnedLuminousTurnBattle->GetState().BattleId,Entry.Value.SourceUnitId);
        const auto* Runner=Actor?Actor->FindComponentByClass<UOGWorldAbilityExecutionComponent>():nullptr;
        // A streamed replacement cannot inherit another actor's accepted cast or fabricate missed contacts.
        if (!Runner || Runner->GetActiveCastId()!=Entry.Key) MissingBodies.Add(Entry.Key);
    }
    // Commit separately: later clock events must not erase cancellation owner-action reactions/rewards.
    MissingBodies.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Id:MissingBodies)
    {
        if (OwnedLuminousTurnBattle->GetState().Status!=EOGTurnBattleStatus::Running) break;
        if (!CancelOwnedWorldAbility(Id,Error)) return false;
    }
    const auto Current=OwnedLuminousTurnBattle->GetState();
    if (Current.Status!=EOGTurnBattleStatus::Running)
    { LastWorldCombatSeconds=Now; WorldCombatFractionalMilliseconds=0; return true; }
    if (Whole>MAX_int64-Current.WorldElapsedMilliseconds) { Error=TEXT("World gameplay clock exhausted."); return false; }
    TGuardValue<bool> Guard(bSubmittingNativeAction,true);
    const int64 Target=Current.WorldElapsedMilliseconds+Whole;
    const int64 NextEffect=OwnedLuminousTurnBattle->GetNextNativeWorldEffectTime();
    TArray<FOGNativeFieldInstance> Fields; OwnedLuminousTurnBattle->GetNativeFields(Fields);
    if (Fields.IsEmpty() && !OwnedLuminousTurnBattle->HasPendingWorldCasts() &&
        !OwnedLuminousTurnBattle->HasIndependentWorldProjectiles() && (NextEffect<0 || NextEffect>Target))
    {
        // No cast can be revoked/completed and no effect is due: only the
        // elapsed cursor may change. Do not acquire a database write lock.
        if (!WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive())
        { Error=TEXT("World cursor requires the current canonical runtime."); return false; }
        FOGTurnBattle Candidate=*OwnedLuminousTurnBattle;
        if (!Candidate.AdvanceWorldCombatClock(Target,Error)) return false;
        *OwnedLuminousTurnBattle=MoveTemp(Candidate);
    }
    else if (!ExecuteWorldCombatMutation(TEXT("combat.world_clock_advanced"),nullptr,INDEX_NONE,false,
        [Target](FOGTurnBattle& Candidate,FString& E){return Candidate.AdvanceWorldCombatClock(Target,E);},Error))
        return false;
    if (OwnedLuminousTurnBattle->GetState().Status==EOGTurnBattleStatus::Completed)
    { LastWorldCombatSeconds=Now; WorldCombatFractionalMilliseconds=0; return true; }
    const int64 Consumed=OwnedLuminousTurnBattle->GetState().WorldElapsedMilliseconds-Current.WorldElapsedMilliseconds;
    LastWorldCombatSeconds=Now; WorldCombatFractionalMilliseconds=Delta-Consumed; return true;
}
bool UOGGameCoreSubsystem::TickWorldCombat(float)
{
    if (ApplicationLifecycle.IsSuspended()) return true;
    BindWorldEventFeed();
    if (bCoreReady && !bReleasingCanonicalRuntime && !bSubmittingNativeAction && IsNativeCombatHandoffPending())
    {
        FString Error;
        if (!CompletePendingNativeCombatHandoff(Error))
        {
            if (Error!=LastWorldCombatClockError) UE_LOG(LogTemp,Warning,TEXT("Committed native handoff waits: %s"),*Error);
            LastWorldCombatClockError=Error; return true;
        }
    }
    FlushCommittedWorldEvents();
    if (IsNativeCombatHandoffPending()) return true;
    if (bCoreReady && !bReleasingCanonicalRuntime && !bSubmittingNativeAction)
    {
        FString Error;
        if (bNativeRecoveryAwaitingWorld && !CompleteNativeWorldRecovery(Error))
        {
            if (Error!=LastWorldCombatClockError) UE_LOG(LogTemp,Warning,TEXT("Native World recovery waits: %s"),*Error);
            LastWorldCombatClockError=Error; return true;
        }
        if (!SynchronizeOwnedEarnedKits(Error))
        {
            if (Error!=LastWorldCombatClockError) UE_LOG(LogTemp,Warning,TEXT("Native earned-kit boundary waits: %s"),*Error);
            LastWorldCombatClockError=Error; return true;
        }
        DispatchCommittedAuthoredPhaseRequest();
        if (!AdvanceOwnedWorldCombatTime(Error) || !AdvanceWorldWithdrawals(Error))
        {
            if (Error!=LastWorldCombatClockError)
                UE_LOG(LogTemp,Warning,TEXT("Native World combat waits for a valid clock/state: %s"),*Error);
            LastWorldCombatClockError=Error;
        }
        else LastWorldCombatClockError.Reset();
    }
    return true;
}

bool UOGGameCoreSubsystem::ValidateOwnedWorldParticipants(const FOGTurnBattleState& State,const FOGEntityId& Ruler,FString& Error) const
{
    if (!WorldStore || !WorldStore->IsOpen() || !Ruler.IsValid())
    { Error=TEXT("World party validation requires its stored Ruler."); return false; }
    if (State.WorldPartyMembers.IsEmpty()) return true;
    if (State.WorldPartyMembers.Num()>3 || State.WorldPartyMembers[0]!=Ruler)
    { Error=TEXT("The immediate World party requires its protagonist and at most two companions."); return false; }
    const auto* Protagonist=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Ruler;});
    TSet<FOGEntityId> Seen;
    for (const auto& Id:State.WorldPartyMembers)
    {
        const auto* Unit=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Id;});
        if (!Id.IsValid() || Seen.Contains(Id) || !Unit || !Protagonist || Unit->TeamIndex!=Protagonist->TeamIndex)
        { Error=TEXT("The immediate World party has a missing, repeated or opposing member."); return false; }
        Seen.Add(Id); bool Commandable=Id==Ruler;
        if (!Commandable && !FOGCharacterWorldStateService(*WorldStore).CanCommandIndividual(
            Ruler,Id,GetCanonicalWorldTick(),NAME_None,Commandable,Error)) return false;
        if (!Commandable) { Error=TEXT("An immediate companion no longer belongs to this Ruler's command authority."); return false; }
    }
    // Independent allies keep their own actual controllers; the immediate
    // party limit does not cap a source-authored army or companion population.
    return true;
}
bool UOGGameCoreSubsystem::ResolveOwnedCombatPhaseEdge(const FOGTurnBattle& Battle,const FOGContentId& PhaseEdgeId,
    EOGCombatExecutionMode& OutMode,FString& Error,FOGCombatPhaseTransitionWitness* OutWitness) const
{
    const auto& State=Battle.GetState();
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Definition=Library && State.EncounterDefinitionId.IsValid()?
        Cast<UOGNativeEncounterDefinition>(Library->Resolve(TEXT("encounter"),State.EncounterDefinitionId)):nullptr;
    const auto* Edge=Definition?Definition->CombatPhaseEdges.FindByPredicate([&](const auto& Candidate)
    { return Candidate.EdgeId==PhaseEdgeId; }):nullptr;
    if (!PhaseEdgeId.IsValid() || !Definition || !Definition->ValidateDefinition(Error) ||
        !Edge || Edge->From!=State.ExecutionMode)
    { if (Error.IsEmpty()) Error=TEXT("No authored transition edge grants this encounter phase change."); return false; }
    const FOGCombatUnitState* Boss=nullptr;
    for (const auto& Unit:State.Units)
        if (Unit.IdentityId==Edge->BossIdentityId && Unit.SkillSet.CurrentForm==Edge->BossVersionId)
        {
            if (Boss) { Error=TEXT("Authored transition boss is ambiguous in this encounter."); return false; }
            Boss=&Unit;
        }
    const auto* History=Boss?Battle.NativeCompletedSkills.Find(Boss->UnitEntityId):nullptr;
    const auto* Receipt=History?History->Find(Edge->CompletedSkillId):nullptr;
    const auto* AcceptedVersion=Receipt?Battle.NativeCompletionVersions.Find(*Receipt):nullptr;
    if (!Receipt || *Receipt<Battle.NativePhaseStartSequence || !AcceptedVersion || *AcceptedVersion!=Edge->BossVersionId)
    { Error=TEXT("The exact authored boss has not completed the transition skill in this phase."); return false; }
    OutMode=Edge->To;
    if (OutWitness)
    {
        OutWitness->EdgeId=Edge->EdgeId;
        OutWitness->BossUnitId=Boss->UnitEntityId;
        OutWitness->BossCompletedVersionId=*AcceptedVersion;
        OutWitness->CompletedSkillId=Edge->CompletedSkillId;
        OutWitness->BossCompletionSequence=*Receipt;
        OutWitness->PreviousPhaseStartSequence=Battle.NativePhaseStartSequence;
    }
    return true;
}
bool UOGGameCoreSubsystem::CanSetOwnedCombatExecutionMode(const FOGContentId& PhaseEdgeId,FString& Error) const
{
    Error.Reset();
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!bCoreReady || bReleasingCanonicalRuntime || !OwnedLuminousTurnBattle)
    { Error=TEXT("No live canonical encounter is available."); return false; }
    EOGCombatExecutionMode Mode;
    if (!ResolveOwnedCombatPhaseEdge(*OwnedLuminousTurnBattle,PhaseEdgeId,Mode,Error)) return false;
    const auto Current=OwnedLuminousTurnBattle->GetState().ExecutionMode;
    if (Mode!=Current)
    {
        if (Current==EOGCombatExecutionMode::Turn && HasStagedTurnMotion(OwnedLuminousTurnBattle->GetState()))
        { Error=TEXT("Settle the staged native Turn contact before changing combat mode."); return false; }
        if (Current==EOGCombatExecutionMode::World && WorldCombatFractionalMilliseconds>=1.0)
        { Error=TEXT("Settle outstanding whole World milliseconds before changing combat mode."); return false; }
    }
    if (Mode==EOGCombatExecutionMode::World &&
        !ValidateOwnedWorldParticipants(OwnedLuminousTurnBattle->GetState(),ActiveCombatRulerId,Error)) return false;
    FOGTurnBattle Candidate=*OwnedLuminousTurnBattle;
    return Candidate.SetExecutionMode(Mode,Error);
}
