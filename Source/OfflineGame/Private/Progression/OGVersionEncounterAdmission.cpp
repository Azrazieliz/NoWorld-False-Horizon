#include "OGPreparedVersionTransition.h"
#include "Characters/OGCharacterEffectiveKit.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGNativeKitAdmission.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "GameFramework/Actor.h"
#include "Dom/JsonObject.h"
#include "Math/OGCheckedCombatClock.h"
#include "Progression/OGCharacterDevelopmentService.h"
#include "Progression/OGCharacterVersionTransitionDefinition.h"
#include "Runtime/OGEarnedKitBoundaryPreparation.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGDomainPowerExecution.h"
#include "World/OGOwnedEquipmentService.h"

namespace OGVersionAdmission
{
bool ExactTerms(const FOGVersionEncounterTerms& Terms,const FOGVersionMechanicsReview& Review,
    FOGCombatUnitState& Unit,FJsonObject& Evidence,FString& Error)
{
    if (Review.Costs.Num()!=Terms.Costs.Num())
    { Error=TEXT("The acquired form has different payment terms."); return false; }
    TArray<TSharedPtr<FJsonValue>> Charges;
    for (int32 Index=0;Index<Review.Costs.Num();++Index)
    {
        const auto& Row=Review.Costs[Index]; const auto& Cost=Terms.Costs[Index];
        auto* Meter=Unit.BattleResources.FindByPredicate([&](const auto& Value){return Value.ResourceId==Cost.ResourceId;});
        if (!Meter || Cost.ResourceId!=Row.ResourceId || Cost.Amount!=Row.Amount || Row.Amount<=0 ||
            Meter->Value!=Row.Before || Row.Amount>Row.Before)
        { Error=TEXT("The form requires its exact reviewed resource amount from the original life."); return false; }
        // Debit only the original meter. A meter newly introduced below
        // cannot be used to buy this transition or refill a retained one.
        Meter->Value-=Row.Amount;
        auto Record=MakeShared<FJsonObject>();
        Record->SetStringField(TEXT("resource_id"),Cost.ResourceId.ToString());
        Record->SetStringField(TEXT("before_exact"),LexToString(Row.Before));
        Record->SetStringField(TEXT("amount_exact"),LexToString(Row.Amount));
        Record->SetStringField(TEXT("after_exact"),LexToString(Meter->Value));
        Charges.Add(MakeShared<FJsonValueObject>(Record));
    }
    Evidence.SetArrayField(TEXT("battle_costs"),MoveTemp(Charges));
    return true;
}

bool ReconstituteStats(IOGWorldStore& Store,FOGCombatUnitState& Unit,const FOGEquipmentCatalog& Catalog,
    const FOGVersionMechanicsReview& Review,int64 Tick,FString& Error)
{
    const auto& Version=Unit.SkillSet.CurrentForm;
    const auto* Kit=UOGCharacterGameplayDefinition::Find(Unit.IdentityId,Version,Error);
    if (!Kit || Kit->EncounterActionDelay<=0 ||
        !UOGCharacterGameplayDefinition::ResolveInstalledBaseStats(Unit.IdentityId,Version,Unit.Stats,Error))
    { if (Error.IsEmpty()) Error=TEXT("No authored timing and statistics exist for this combat form."); return false; }
    Unit.EquipmentDelayReference=Kit->EncounterActionDelay;
    Unit.EquipmentSpeedReference=Unit.Stats.Speed;
    Unit.bHasEquipmentStatProjection=false; Unit.EquipmentBaseStats={};
    Unit.bHasDevelopmentStatProjection=false; Unit.DevelopmentBaseStats={};
    if ((!Review.Equipment.IsEmpty() && !FOGOwnedEquipmentService(Store).ProjectCombatUnit(Unit,Catalog,Error)) ||
        !FOGCharacterDevelopmentService(Store).ProjectCombatUnit(Unit,Error,TOptional<int64>(Tick)) ||
        !OGCheckedCombatClock::TryScaleDelay(Unit.EquipmentDelayReference,Unit.EquipmentSpeedReference,
            Unit.Stats.Speed,Unit.DefaultActionDelay) ||
        Unit.Stats.MaxHp!=Review.NextMaximum || Unit.CurrentHp!=Review.CurrentHp ||
        !Unit.Stats.MaxHp.HasValidExactEncoding() || Unit.Stats.MaxHp.GetSign()<=0)
    { if (Error.IsEmpty()) Error=TEXT("The prepared form no longer matches the reviewed health, timing or progression."); return false; }
    // Existing schedule and admitted effects keep their original clocks.
    // These are ordinary HP; independent overflow/barriers are effects.
    if (FOGLargeNumber::Compare(Unit.CurrentHp,Unit.Stats.MaxHp)>0) Unit.CurrentHp=Unit.Stats.MaxHp;
    return true;
}
}

bool FOGPreparedVersionTransition::Stage(const FOGCharacterManifestationRecord& Next,
    const UOGCharacterVersionTransitionDefinition& Rule,const FOGEquipmentCatalog& Catalog,
    FOGWorldEvent& Event,const TSharedRef<FJsonObject>& Payload,FString& Error)
{
    if (!Intact(Error) || !Candidate || Event.PrimaryEntity!=Subject || Event.WorldTick!=WorldTick ||
        Event.EventType!=TEXT("character.version_transition") || !Event.EventId.IsValid() ||
        Next.ManifestationId!=Subject || Next.OwningRulerId!=Owner || Next.IdentityId!=Rule.IdentityId ||
        Next.ActiveVersionId!=Rule.ToVersionId || !PreparePlacement(*Payload,Error) ||
        !VerifyPreparation(*Payload,Event.EventId,Error))
    { if (Error.IsEmpty()) Error=TEXT("The encounter lost its actual prepared body or acquired form."); return false; }
    const auto* Terms=Rule.SettledEncounterTerms.FindByPredicate([&](const auto& Row){return Row.Mode==Before.ExecutionMode;});
    auto* Registry=UOGDefinitionLibrary::Get();
    const FOGDefinitionResolver Resolve=[Registry](FName System,const FOGContentId& Id)
    { return Registry->Resolve(System,Id); };
    if (!Terms || Registry->Resolve(TEXT("character_version_transition"),Rule.DefinitionId)!=&Rule ||
        !Rule.ValidateResolvedReferences(Resolve,Error)) return false;
    auto* Host=Core.GetOptionalPackageHost();
    FOGNativeEarnedKitAdmission Admission;
    const auto* Source=Candidate->FindUnit(Subject);
    if (!Source || !FOGEarnedKitBoundaryPreparation::MaterializeVersion(*Origin,*Source,Rule.ToVersionId,
        WorldTick,Host,Admission,PreparedConsumers,Error)) return false;

    const TArray<TSharedPtr<FJsonValue>>* Capabilities=nullptr;
    if (!Payload->TryGetArrayField(TEXT("prepared_capabilities"),Capabilities) || !Capabilities) return false;
    TArray<FName> Required;
    for (const auto& Value:*Capabilities) Required.Add(FName(*Value->AsString()));
    {
        TGuardValue<bool> Evaluating(Core.bEvaluatingCanonicalCombatTransaction,true);
        Candidate->LastNativeReactions.Reset();
        auto* Old=Candidate->FindMutableUnit(Subject);
        if (!Old) return false;
        for (const auto& Meter:Old->BattleResources)
            if (!Candidate->ValidateNativeResource(*Old,Meter,Error)) return false;
        if (!OGVersionAdmission::ExactTerms(*Terms,Seen,*Old,*Payload,Error) ||
            !Candidate->ApplyPreparedKitAdmission(Admission,&Rule,Error)) return false;
        auto* Changed=Candidate->FindMutableUnit(Subject);
        bool Allowed=false;
        if (!Changed || !OGVersionAdmission::ReconstituteStats(*Origin,*Changed,Catalog,Seen,WorldTick,Error) ||
            !FOGDomainPowerExecution::ApplyCombatProjection(*Origin,*Candidate,WorldTick,Host,Error,Owner) ||
            !Candidate->SourceCapabilities || !Candidate->SourceCapabilities(*Changed,Required,Allowed,Error) || !Allowed)
        { if (Error.IsEmpty()) Error=TEXT("Native capabilities and canonical form consequences no longer agree."); return false; }
        for (const auto& Meter:Changed->BattleResources)
            if (!Candidate->ValidateNativeResource(*Changed,Meter,Error)) return false;
    }
    const auto* Changed=Candidate->FindUnit(Subject);
    if (!Changed || !Intact(Error) || !FOGCharacterEffectiveKit::Matches(*Origin,*Changed,WorldTick,Host,Error) ||
        Candidate->GetLog().GetNextSequence()!=Seen.Sequence || Candidate->GetNativeAbilityRevision()<=Seen.AbilityRevision ||
        !Candidate->ValidateCombatSequenceAdmission(Error) ||
        !Core.ValidateCanonicalEncounterParticipants(Candidate->GetState(),Owner,WorldTick,Error))
    { if (Error.IsEmpty()) Error=TEXT("The retained encounter cannot prove this continuing form's current authority."); return false; }
    TArray<FOGWorldAbilityCastView> Casts; Candidate->GetWorldCasts(Casts);
    if (!FOGCombatActionJournal::BuildWorldRuntimeEvent(Before,Candidate->GetState(),{},Owner,WorldTick,
        TEXT("combat.earned_kits_admitted"),nullptr,INDEX_NONE,Casts,Receipt,Error)) return false;
    auto* History=Candidate->NativeKitAdmissionHistory.Find(Subject);
    if (!History || History->IsEmpty() || History->Last().VersionRuleId!=Rule.DefinitionId ||
        History->Last().Skills.CurrentForm!=Rule.FromVersionId || History->Last().TransitionId.IsValid() ||
        !Event.EventId.IsValid() || Event.EventId==Receipt.EventId)
    { Error=TEXT("The encounter cannot identify the exact retained Version edge."); return false; }
    auto& Edge=History->Last();
    Edge.TransitionId=Event.EventId; Edge.CombatReceiptId=Receipt.EventId; Edge.PriorCombatReceiptId=Seen.PriorReceipt;
    Edge.TransitionLifeId=Seen.Life; Edge.TransitionSequence=Seen.Sequence;
    Edge.TransitionRevision=Candidate->GetNativeAbilityRevision();
    Event.RelatedEntities.AddUnique(Seen.Battle);
    Payload->SetStringField(TEXT("battle_id"),Seen.Battle.ToString());
    Payload->SetStringField(TEXT("combat_admission_id"),Receipt.EventId.ToString());
    Payload->SetStringField(TEXT("prior_combat_receipt_id"),Seen.PriorReceipt.ToString());
    Payload->SetStringField(TEXT("life_id"),Seen.Life.ToString());
    Payload->SetStringField(TEXT("prior_vitality_receipt_id"),Seen.VitalityReceipt.ToString());
    Payload->SetStringField(TEXT("combat_sequence_exact"),LexToString(Seen.Sequence));
    Payload->SetStringField(TEXT("kit_revision_before_exact"),LexToString(Seen.AbilityRevision));
    Payload->SetStringField(TEXT("kit_revision_after_exact"),LexToString(Edge.TransitionRevision));
    Payload->SetStringField(TEXT("hp_exact_before"),Seen.CurrentHp.ToExactString());
    Payload->SetStringField(TEXT("hp_exact_after"),Changed->CurrentHp.ToExactString());
    Payload->SetStringField(TEXT("max_hp_exact_before"),Seen.PreviousMaximum.ToExactString());
    Payload->SetStringField(TEXT("max_hp_exact_after"),Seen.NextMaximum.ToExactString());
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson))) return false;

    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Root) || !Root) return false;
    auto Proof=MakeShared<FJsonObject>();
    Proof->SetStringField(TEXT("schema"),TEXT("noworld.earned_version_admission.v1"));
    Proof->SetStringField(TEXT("manifestation_id"),Subject.ToString());
    Proof->SetStringField(TEXT("transition_id"),Event.EventId.ToString());
    Proof->SetStringField(TEXT("transition_event_json"),Event.PayloadJson);
    Proof->SetStringField(TEXT("previous_authority_json"),Edge.AuthorityJson);
    Proof->SetStringField(TEXT("admitted_authority_json"),Changed->EffectiveKitAuthorityJson);
    Root->SetObjectField(TEXT("version_transition"),Proof);
    Receipt.RelatedEntities.AddUnique(Subject);
    Receipt.PayloadJson.Reset();
    if (!FJsonSerializer::Serialize(Root.ToSharedRef(),TJsonWriterFactory<>::Create(&Receipt.PayloadJson)) ||
        !Core.AttachCanonicalCombatEvidence(*Candidate,Seen.Sequence,Receipt,Error) ||
        !Core.PinEncounterDefinitions(*Candidate,Consumers,Error) || !Intact(Error)) return false;
    for (const auto& Consumer:Consumers)
        if (!Consumer || !Consumer->ValidateResidency(Error)) return false;
    // Re-read the immutable sibling using the same acceptance path as
    // recovery before allowing this candidate to replace a playable checkpoint.
    TMap<FOGEntityId,int32> Pending;
    GatherHistory(*Candidate,Pending);
    if (!Origin->AppendWorldEvent(Event,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Root) || !Root ||
        !VerifyHistoricalEdge(*Origin,*Candidate,Receipt,*Root,Pending,Error) ||
        !Origin->AppendWorldEvent(Receipt,Error) ||
        !FOGCombatVitalityService(*Origin).Commit(Before,Candidate->GetState(),Owner,Receipt,Error) ||
        !Core.PersistNativeEncounter(*Candidate,Owner,Receipt,nullptr,false,Error,&Consumers,this)) return false;
    return Intact(Error);
}

void FOGPreparedVersionTransition::Publish(TFunction<void()>& PublishPresentation)
{
    // One durable success. Keep the submitting guard through the prepared
    // body exchange and ordinary recoverable combat publication. Neither this
    // nor a presentation retry has an entry point to charge or write again.
    *Core.OwnedLuminousTurnBattle=MoveTemp(*Candidate);
    Core.ActiveEncounterDefinitionConsumers=MoveTemp(Consumers);
    Core.LastNativeBattleReceipt=Receipt.EventId;
    Core.LastEarnedKitAttempt.Reset();
    Core.SetCommittedNativeCombatProvenance(Receipt,Core.OwnedLuminousTurnBattle->GetState(),nullptr);
    PublishPresentation();
    if (Body.IsValid() && Core.GetOwnedNativeEncounter()==Original && Core.LastNativeBattleReceipt==Receipt.EventId)
        if (auto* Binding=Body->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
            Binding && Binding->IsBoundTo(Seen.Battle,Subject))
        {
            FString Pending;
            if (!Binding->RefreshCanonicalEncounter(Pending))
                UE_LOG(LogTemp,Warning,TEXT("Committed form is waiting for its exact body: %s"),*Pending);
        }
    if (Core.GetOwnedNativeEncounter()==Original && Core.LastNativeBattleReceipt==Receipt.EventId &&
        Core.GetWorldStore()==Origin && Core.IsCoreReady())
        Core.QueueNativeCombatPublication(Receipt,{});
}
