#include "OGCharacterAdvancementInternal.h"
#include "Progression/OGFactorService.h"
#include "Progression/OGCharacterSkillSynthesisService.h"

using namespace OGAdvancement;

bool FOGCharacterAdvancementService::Qualify(const FOGCharacterAdvancementRequest& Request,int64 Tick,
    FOGCharacterAdvancementQualification& Out,FString& Error) const
{
    Out={}; auto* Rule=Definition(Request.DefinitionId,Error);
    if (!Rule) return false;
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,Error)) return false;
    return QualifyResolved(*Rule,Request,Tick,Out,Error);
}

bool FOGCharacterAdvancementService::QualifyResolved(const UOGCharacterAdvancementDefinition& Rule,
    const FOGCharacterAdvancementRequest& Request,int64 Tick,FOGCharacterAdvancementQualification& Out,FString& Error) const
{
    Out={}; Error.Reset(); FName Kind;
    if (!CurrentIndividual(Store,Request,Tick,Kind,Error)) return false;
    if (!Rule.SubjectKinds.Contains(Kind)) { Out.Reason=TEXT("This development does not apply to the individual's existence."); return true; }
    if (Rule.IdentityId.IsValid() || Rule.VersionId.IsValid() || !Rule.RequiredCurrentRarity.IsNone())
    {
        bool Found=false; FOGCharacterManifestationRecord Copy;
        if (!Store.TryReadCharacterManifestation(Request.SubjectId,Found,Copy,Error)) return false;
        if (!Found || (Rule.IdentityId.IsValid() && Copy.IdentityId!=Rule.IdentityId) ||
            (Rule.VersionId.IsValid() && Copy.ActiveVersionId!=Rule.VersionId) ||
            (!Rule.RequiredCurrentRarity.IsNone() && Copy.CurrentRarity!=Rule.RequiredCurrentRarity))
        { Out.Reason=TEXT("The actual Identity, continuing Version or Current Rarity does not match this authored development."); return true; }
    }
    FOGWorldEvent Source; TSharedPtr<FJsonObject> Payload;
    if (!ReadSource(Store,Request,Tick,Source,Payload,Error)) return false;
    if (!Rule.AcceptedSourceEventTypes.Contains(Source.EventType))
    { Out.Reason=TEXT("The source activity is not a canonical acquisition/development route for this rule."); return true; }
    auto C=Context(Request,Tick,Payload,Host); bool Eligible=false;
    auto Evidence=MakeShared<FJsonObject>(); Evidence->SetStringField(TEXT("subject_id"),Request.SubjectId.ToString());
    Evidence->SetStringField(TEXT("source_event_id"),Source.EventId.ToString());
    PutInteger(Evidence,TEXT("world_tick"),Tick); Evidence->SetObjectField(TEXT("canonical_conditions"),C.Evidence);
    const auto Missing=[&](const FString& Reason)
    { Out.Reason=Reason; Out.EvidenceJson=Write(Evidence); return true; };
    if (Source.EventType==FOGCombatPersonalExperience::EventType())
    {
        bool FoundLife=false; FOGEntityId Life,ObservedLife;
        if (!Id(Payload,TEXT("life_id"),ObservedLife) ||
            !FOGCombatVitalityService::TryReadCurrentLife(Store,Request.SubjectId,FoundLife,Life,Error)) return false;
        if (!FoundLife || Life!=ObservedLife)
            return Missing(TEXT("Only the participating life can develop directly from this combat record."));
        if (!FOGCombatPersonalExperience::Satisfies(Rule.PersonalCombat,*Payload,Eligible,Error)) return false;
        if (!Eligible) return Missing(TEXT("The actual skill use, contribution or combat result did not meet this development's terms."));
        Evidence->SetStringField(TEXT("personal_combat_receipt"),Source.EventId.ToString());
    }
    if (!FOGStrategicRuleExecution::Evaluate(Store,Rule.EligibilityJson,C,Eligible,Error)) return false;
    if (!Eligible) return Missing(TEXT("Actual development prerequisites have not been fulfilled."));
    if (!Rule.PowerFoundationJson.IsEmpty())
    {
        auto Power=C; Power.Evidence=MakeShared<FJsonObject>();
        if (!FOGStrategicRuleExecution::Evaluate(Store,Rule.PowerFoundationJson,Power,Eligible,Error)) return false;
        Evidence->SetObjectField(TEXT("power_foundation"),Power.Evidence);
        if (!Eligible) return Missing(TEXT("The required actual power/Existence foundation has not been reached."));
    }
    TArray<FOGEntitySkillRecord> Skills;
    if (!Store.ListEntitySkills(Request.SubjectId,Skills,Error)) return false;
    TArray<TSharedPtr<FJsonValue>> SkillProofs;
    for (const auto& Requirement:Rule.RequiredSkills)
    {
        const auto* Skill=Skills.FindByPredicate([&](const auto& R){return R.SkillId==Requirement.SkillId;});
        bool Matches=false;
        if (!Skill) return Missing(TEXT("A required learned technique has not been acquired."));
        if (!FOGCharacterProgressionService::ReadSkillStateAt(Store,*Skill,Requirement.State,Tick,Matches,Error)) return false;
        if (!Matches) return Missing(TEXT("A required technique is not in its authored usable/mastery state."));
        TSharedPtr<FJsonObject> State;
        if (!DevelopmentObject(Skill->DevelopmentStateJson,State,Error)) return false;
        auto Proof=MakeShared<FJsonObject>(); Proof->SetStringField(TEXT("skill_id"),Skill->SkillId.ToString());
        Proof->SetStringField(TEXT("state"),Skill->CurrentState.ToString());
        PutInteger(Proof,TEXT("learned_world_tick"),Skill->LearnedWorldTick);
        auto Observed=MakeShared<FJsonObject>();
        for (const auto& Required:Requirement.MinimumPractice)
        {
            FOGLargeNumber Actual;
            if (!Practice(State,Required.Key,Actual,Error)) return false;
            Observed->SetStringField(Required.Key.ToString(),Actual.ToExactString());
            if (FOGLargeNumber::Compare(Actual,Required.Value)<0)
            { Proof->SetObjectField(TEXT("practice"),Observed); SkillProofs.Add(MakeShared<FJsonValueObject>(Proof));
              Evidence->SetArrayField(TEXT("skills"),SkillProofs); return Missing(TEXT("Actual practice/mastery evidence is below the authored requirement.")); }
        }
        Proof->SetObjectField(TEXT("practice"),Observed);
        TArray<FOGSkillProvenanceRecord> Provenance;
        if (!Store.ListSkillProvenance(Request.SubjectId,Skill->SkillId,Provenance,Error)) return false;
        TArray<TSharedPtr<FJsonValue>> Sources;
        for (const auto& Row:Provenance)
        {
            if (Row.SourceWorldTick>Tick) { Error=TEXT("Skill proof cannot borrow later developmental evidence."); return false; }
            auto P=MakeShared<FJsonObject>(); P->SetStringField(TEXT("kind"),Row.SourceKind.ToString());
            P->SetStringField(TEXT("source"),Row.SourceContentOrEntityId); PutInteger(P,TEXT("tick"),Row.SourceWorldTick);
            Sources.Add(MakeShared<FJsonValueObject>(P));
        }
        Proof->SetArrayField(TEXT("sources"),Sources); SkillProofs.Add(MakeShared<FJsonValueObject>(Proof));
    }
    Evidence->SetArrayField(TEXT("skills"),SkillProofs);
    TArray<FOGFactorInstanceRecord> Factors;
    if (!Store.ListFactorInstancesByOwner(Request.SubjectId,Factors,Error)) return false;
    TArray<TSharedPtr<FJsonValue>> FactorProofs;
    for (const auto& Requirement:Rule.RequiredFactors)
    {
        bool Found=false;
        for (const auto& Factor:Factors)
        {
            if (Factor.FactorId!=Requirement.FactorId || Factor.AcquiredWorldTick>Tick) continue;
            TSharedPtr<FJsonObject> State; int64 Observed=Factor.AcquiredWorldTick;
            if (!DevelopmentObject(Factor.StateJson,State,Error) ||
                !Integer(State,TEXT("development_observed_world_tick_exact"),Observed,Factor.AcquiredWorldTick)) return false;
            if (Observed>Tick) { Error=TEXT("Factor qualification cannot use future developed substance."); return false; }
            FString Substance; State->TryGetStringField(TEXT("substance_id"),Substance);
            if ((Requirement.SubstanceId.IsValid() && Requirement.SubstanceId!=FOGContentId(Substance)) ||
                (Requirement.MinimumPurityBps>=0 && Factor.PurityBps<Requirement.MinimumPurityBps) ||
                (Requirement.MinimumMaturityBps>=0 && Factor.MaturityBps<Requirement.MinimumMaturityBps) ||
                (Requirement.MinimumCompletenessBps>=0 && Factor.CompletenessBps<Requirement.MinimumCompletenessBps)) continue;
            auto Proof=MakeShared<FJsonObject>(); Proof->SetStringField(TEXT("instance_id"),Factor.FactorInstanceId.ToString());
            Proof->SetStringField(TEXT("factor_id"),Factor.FactorId.ToString()); Proof->SetStringField(TEXT("substance_id"),Substance);
            Proof->SetStringField(TEXT("source_entity_id"),Factor.SourceEntityId.ToString());
            Proof->SetNumberField(TEXT("purity_bps"),Factor.PurityBps); Proof->SetNumberField(TEXT("maturity_bps"),Factor.MaturityBps);
            Proof->SetNumberField(TEXT("completeness_bps"),Factor.CompletenessBps); PutInteger(Proof,TEXT("observed_world_tick"),Observed);
            TArray<FOGFactorCausalContribution> Lineage;
            if (!FOGFactorService(Store).ReadCausalLineage(Factor.FactorInstanceId,Tick,Lineage,Error)) return false;
            TArray<TSharedPtr<FJsonValue>> Parents;
            for (const auto& Parent:Lineage)
            {
                auto Entry=MakeShared<FJsonObject>(); Entry->SetStringField(TEXT("instance_id"),Parent.ParentFactorInstanceId.ToString());
                Entry->SetStringField(TEXT("relation"),Parent.RelationKind.ToString()); Entry->SetBoolField(TEXT("ancestral"),Parent.bAncestral);
                PutInteger(Entry,TEXT("integration_world_tick"),Parent.IntegrationWorldTick);
                if (Parent.ReceiptId.IsValid()) Entry->SetStringField(TEXT("receipt_id"),Parent.ReceiptId.ToString());
                if (Parent.SourceEventId.IsValid()) Entry->SetStringField(TEXT("source_event_id"),Parent.SourceEventId.ToString());
                Parents.Add(MakeShared<FJsonValueObject>(Entry));
            }
            Proof->SetArrayField(TEXT("parents"),Parents); FactorProofs.Add(MakeShared<FJsonValueObject>(Proof)); Found=true; break;
        }
        if (!Found) return Missing(TEXT("The required Factor substance, maturity or completeness is absent."));
    }
    Evidence->SetArrayField(TEXT("factors"),FactorProofs);
    TArray<TSharedPtr<FJsonValue>> FactorSources;
    TSet<FOGEntityId> ConsumedConstituents;
    for (const auto& Operation:Rule.Operations)
    {
        if (Operation.Kind!=EOGCharacterAdvancementOperation::Factor || Operation.SourceFactors.IsEmpty()) continue;
        bool Satisfied=false; FString Reason; TArray<FResolvedFactorSource> Sources;
        if (!ResolveFactorSources(Store,Host,Request,Source,Payload,Operation,Satisfied,Sources,Reason,Error)) return false;
        if (!Satisfied) return Missing(Reason);
        for (const auto& Resolved:Sources)
        {
            if (Resolved.DispositionReceipt.IsValid())
            {
                if (ConsumedConstituents.Contains(Resolved.Factor.FactorInstanceId))
                    return Missing(TEXT("Two operations claim the same donor contribution."));
                ConsumedConstituents.Add(Resolved.Factor.FactorInstanceId);
                FOGCharacterAdvancementRequest Donor=Request; Donor.SubjectId=Resolved.Factor.OwnerEntityId;
                FName DonorKind;
                if (!CurrentIndividual(Store,Donor,Tick,DonorKind,Error)) return false;
            }
            FactorSources.Add(MakeShared<FJsonValueObject>(Resolved.Evidence));
        }
    }
    Evidence->SetArrayField(TEXT("factor_sources"),FactorSources);
    TArray<TSharedPtr<FJsonValue>> Inventions;
    for (const auto& Operation:Rule.Operations)
    {
        if (Operation.Kind!=EOGCharacterAdvancementOperation::SkillInvention) continue;
        bool Qualified=false; FString Reason; TSharedPtr<FJsonObject> Proof;
        if (!FOGCharacterSkillSynthesisService::Qualify(Store,Host,Request,Operation,Tick,Qualified,Proof,Reason,Error)) return false;
        if (!Qualified) return Missing(Reason);
        Inventions.Add(MakeShared<FJsonValueObject>(Proof));
    }
    Evidence->SetArrayField(TEXT("skill_inventions"),Inventions);
    TArray<TSharedPtr<FJsonValue>> ClassProofs;
    for (const auto& Requirement:Rule.RequiredClasses)
    {
        bool Found=false; FOGEntityClassRecord Class;
        if (!Store.TryReadEntityClass(Request.SubjectId,Requirement.ClassId,Found,Class,Error)) return false;
        if (!Found || Class.AttainedTier!=Requirement.AttainedTier ||
            (!Requirement.ExpressionState.IsNone() && Class.CurrentExpressionState!=Requirement.ExpressionState))
            return Missing(TEXT("The required discipline/mastery or current expression has not been attained."));
        if (Class.RecognizedWorldTick>Tick || Class.UpdatedWorldTick>Tick)
        { Error=TEXT("Class qualification cannot use later recognition or expression."); return false; }
        bool Mandate=false;
        if (Requirement.bRequireActiveGrandMandate &&
            !FOGClassRecognitionService::ReadActiveMandateAt(Store,Requirement.ClassId,Request.SubjectId,Tick,Mandate,Error)) return false;
        if (Requirement.bRequireActiveGrandMandate && !Mandate) return Missing(TEXT("The individual does not hold the required current Grand mandate."));
        auto Proof=MakeShared<FJsonObject>(); Proof->SetStringField(TEXT("class_id"),Class.ClassId.ToString());
        Proof->SetStringField(TEXT("tier"),Class.AttainedTier.ToString()); Proof->SetStringField(TEXT("expression"),Class.CurrentExpressionState.ToString());
        Proof->SetBoolField(TEXT("active_grand_mandate"),Mandate); PutInteger(Proof,TEXT("recognized_world_tick"),Class.RecognizedWorldTick);
        ClassProofs.Add(MakeShared<FJsonValueObject>(Proof));
    }
    Evidence->SetArrayField(TEXT("classes"),ClassProofs);
    TArray<TSharedPtr<FJsonValue>> EventProofs;
    for (const auto& Requirement:Rule.RequiredEvents)
    {
        const FOGEntityId Subject=Requirement.Subject==TEXT("actor")?Request.ActorId:Request.SubjectId;
        FOGWorldEventCursor Cursor; int64 Count=0; TSet<FOGEntityId> Witnesses;
        while (Count<Requirement.MinimumDistinctEvents)
        {
            TArray<FOGWorldEvent> Events; FOGWorldEventCursor Next;
            if (!Store.ListWorldEventsPage(Subject,Requirement.EventType,false,128,Cursor,Events,Next,Error)) return false;
            for (const auto& Event:Events)
            {
                if (Event.WorldTick>Tick || Event.WorldTick<0 || Event.EventType!=Requirement.EventType ||
                    !Mentions(Event,Subject) || Witnesses.Contains(Event.EventId)) continue;
                TSharedPtr<FJsonObject> Fact;
                if (!Read(Event.PayloadJson,Fact,Error) ||
                    !FOGCombatPersonalExperience::Verify(Store,Event,Subject,Fact,Error)) return false;
                auto EC=C; EC.Facts=Fact; EC.Evidence=MakeShared<FJsonObject>();
                EC.Bindings.Add(TEXT("proof_event"),Event.EventId);
                bool Matches=false;
                if (!FOGStrategicRuleExecution::Evaluate(Store,Requirement.PredicateJson,EC,Matches,Error)) return false;
                if (!Matches) continue;
                Witnesses.Add(Event.EventId); ++Count;
                auto Proof=MakeShared<FJsonObject>(); Proof->SetStringField(TEXT("event_id"),Event.EventId.ToString());
                Proof->SetStringField(TEXT("event_type"),Event.EventType.ToString()); PutInteger(Proof,TEXT("world_tick"),Event.WorldTick);
                Proof->SetStringField(TEXT("subject_id"),Subject.ToString()); Proof->SetObjectField(TEXT("observations"),EC.Evidence);
                EventProofs.Add(MakeShared<FJsonValueObject>(Proof));
                if (Count>=Requirement.MinimumDistinctEvents) break;
            }
            if (!Next.EventId.IsValid()) break;
            if (Next.EventId==Cursor.EventId) { Error=TEXT("Development proof pagination did not advance."); return false; }
            Cursor=Next;
        }
        if (Count<Requirement.MinimumDistinctEvents)
        { Evidence->SetArrayField(TEXT("events"),EventProofs); return Missing(TEXT("The required genuine historical proofs have not occurred.")); }
    }
    Evidence->SetArrayField(TEXT("events"),EventProofs);
    bool RankFound=false; FOGEntityRankStateRecord Rank;
    if (!Store.TryReadEntityRankState(Request.SubjectId,RankFound,Rank,Error)) return false;
    if (RankFound)
    {
        if (!FOGRankService::ValidateObservationTick(Rank,Tick,Error)) return false;
        auto RP=MakeShared<FJsonObject>(); RP->SetStringField(TEXT("attained_rank"),Rank.AttainedRankId.ToString());
        RP->SetNumberField(TEXT("attained_level"),Rank.AttainedLevel); RP->SetStringField(TEXT("effective_rank"),Rank.EffectiveRankId.ToString());
        RP->SetNumberField(TEXT("effective_level"),Rank.EffectiveLevel); RP->SetStringField(TEXT("peak_rank"),Rank.PeakRankId.ToString());
        RP->SetNumberField(TEXT("peak_level"),Rank.PeakLevel); Evidence->SetObjectField(TEXT("rank"),RP);
    }
    TMap<FOGContentId,int64> Costs;
    for (const auto& Cost:Rule.Costs)
    {
        if (Cost.Amount>MAX_int64-Costs.FindRef(Cost.ResourceId))
        { Error=TEXT("The authored development costs exceed their exact resource representation."); return false; }
        Costs.FindOrAdd(Cost.ResourceId)+=Cost.Amount;
    }
    auto ResourceProof=MakeShared<FJsonObject>();
    for (const auto& Cost:Costs)
    {
        bool Found=false; int64 Amount=0;
        if (!Store.TryReadResourceBalance(Request.ActorId,Cost.Key,Found,Amount,Error,Tick)) return false;
        PutInteger(ResourceProof,*Cost.Key.ToString(),Amount);
        if (Amount<Cost.Value)
        { Evidence->SetObjectField(TEXT("resources"),ResourceProof); return Missing(TEXT("The actual development costs are not available.")); }
    }
    Evidence->SetObjectField(TEXT("resources"),ResourceProof);
    Out.bQualified=true; Out.EvidenceJson=Write(Evidence); return true;
}
