#include "Progression/OGPersonalWorldSynthesis.h"
#include "Progression/OGHigherOrderProgressionService.h"
#include "OGCharacterAdvancementInternal.h"
#include "World/OGSharedWorldStateService.h"

using namespace OGAdvancement;

namespace
{
bool NativeRef(const FOGDefinitionReference& Ref)
{ return Ref.Id.IsValid() && Ref.MinimumVersion>0 && !Ref.System.IsNone(); }
TSharedPtr<FJsonObject> ReferenceJson(const FOGDefinitionReference& Ref)
{
    auto O=MakeShared<FJsonObject>(); O->SetStringField(TEXT("system"),Ref.System.ToString());
    O->SetStringField(TEXT("id"),Ref.Id.ToString()); O->SetNumberField(TEXT("minimum_version"),Ref.MinimumVersion); return O;
}
bool ReferenceFromJson(const TSharedPtr<FJsonObject>& Object,FOGDefinitionReference& Ref,FString& Error)
{
    FString System,Id; int32 Minimum=0;
    if (!Object || !Object->TryGetStringField(TEXT("system"),System) || !Object->TryGetStringField(TEXT("id"),Id) ||
        !Object->TryGetNumberField(TEXT("minimum_version"),Minimum))
    { Error=TEXT("Personal World native source reference is malformed."); return false; }
    Ref.System=FName(*System); Ref.Id=FOGContentId(Id); Ref.MinimumVersion=Minimum;
    if (!NativeRef(Ref)) { Error=TEXT("Personal World native source identity is invalid."); return false; }
    return true;
}
bool BuildPersonalFacts(IOGWorldStore& Store,const FOGEntityId& Subject,int64 Tick,
    const UOGPersonalWorldSynthesisDefinition& Rule,const TSharedPtr<FJsonObject>& Previous,
    const TSharedPtr<FJsonObject>& Source,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    Out=MakeShared<FJsonObject>(); Out->SetObjectField(TEXT("previous_world"),Previous); Out->SetObjectField(TEXT("source_outcome"),Source);
    auto Self=MakeShared<FJsonObject>(); Out->SetObjectField(TEXT("self"),Self);
    bool Found=false; FName Kind; FString Entity; int64 Revision=0;
    if (!Store.TryReadEntity(Subject,Found,Kind,Entity,Revision,Error) || !Found) return false;
    TSharedPtr<FJsonObject> EntityState;
    if (!DevelopmentObject(Entity,EntityState,Error)) return false;
    Self->SetObjectField(TEXT("state"),EntityState); Self->SetStringField(TEXT("entity_id"),Subject.ToString());
    TArray<FOGFactorInstanceRecord> Factors;
    if (!Store.ListFactorInstancesByOwner(Subject,Factors,Error)) return false;
    auto FactorValues=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> FactorIds;
    for (const auto& Factor:Factors)
    {
        if (Factor.AcquiredWorldTick>Tick) { Error=TEXT("Personal World cannot borrow future acquired existence."); return false; }
        TSharedPtr<FJsonObject> Value;
        if (!DevelopmentObject(Factor.StateJson,Value,Error)) return false;
        int64 Observed=Factor.AcquiredWorldTick;
        if (!Integer(Value,TEXT("development_observed_world_tick_exact"),Observed,Factor.AcquiredWorldTick) || Observed>Tick)
        { Error=TEXT("Personal World cannot use future developed Factor substance."); return false; }
        Value->SetStringField(TEXT("instance_id"),Factor.FactorInstanceId.ToString()); Value->SetStringField(TEXT("factor_id"),Factor.FactorId.ToString());
        Value->SetNumberField(TEXT("purity_bps"),Factor.PurityBps); Value->SetNumberField(TEXT("maturity_bps"),Factor.MaturityBps);
        Value->SetNumberField(TEXT("completeness_bps"),Factor.CompletenessBps); Value->SetNumberField(TEXT("expression_bps"),Factor.ExpressionWeightBps);
        FactorValues->SetObjectField(Factor.FactorInstanceId.ToString(),Value); FactorIds.Add(MakeShared<FJsonValueString>(Factor.FactorId.ToString()));
    }
    Self->SetObjectField(TEXT("factor_instances"),FactorValues); Self->SetArrayField(TEXT("factors"),FactorIds);
    TArray<FOGEntityClassRecord> Classes;
    if (!Store.ListEntityClasses(Subject,Classes,Error)) return false;
    auto ClassValues=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> ClassIds;
    for (const auto& Class:Classes)
    {
        if (Class.RecognizedWorldTick>Tick || Class.UpdatedWorldTick>Tick)
        { Error=TEXT("Personal World cannot use future Class mastery."); return false; }
        auto Value=MakeShared<FJsonObject>(); Value->SetStringField(TEXT("tier"),Class.AttainedTier.ToString());
        Value->SetStringField(TEXT("expression"),Class.CurrentExpressionState.ToString());
        ClassValues->SetObjectField(Class.ClassId.ToString(),Value); ClassIds.Add(MakeShared<FJsonValueString>(Class.ClassId.ToString()));
    }
    Self->SetObjectField(TEXT("class_states"),ClassValues); Self->SetArrayField(TEXT("classes"),ClassIds);
    TArray<FOGEntitySkillRecord> Skills;
    if (!Store.ListEntitySkills(Subject,Skills,Error)) return false;
    auto SkillValues=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> AvailableSkills;
    for (const auto& Skill:Skills)
    {
        bool Current=false;
        if (!FOGCharacterProgressionService::ReadSkillStateAt(Store,Skill,Skill.CurrentState,Tick,Current,Error)) return false;
        if (!Current) continue;
        TSharedPtr<FJsonObject> Value;
        if (!DevelopmentObject(Skill.DevelopmentStateJson,Value,Error)) return false;
        Value->SetStringField(TEXT("state"),Skill.CurrentState.ToString());
        SkillValues->SetObjectField(Skill.SkillId.ToString(),Value);
        if (Skill.CurrentState!=TEXT("sealed") && Skill.CurrentState!=TEXT("lost")) AvailableSkills.Add(MakeShared<FJsonValueString>(Skill.SkillId.ToString()));
    }
    Self->SetObjectField(TEXT("skill_states"),SkillValues); Self->SetArrayField(TEXT("available_skills"),AvailableSkills);
    FOGEntityRankStateRecord Rank;
    if (!Store.TryReadEntityRankState(Subject,Found,Rank,Error)) return false;
    if (Found)
    {
        if (!FOGRankService::ValidateObservationTick(Rank,Tick,Error)) return false;
        auto Value=MakeShared<FJsonObject>(); Value->SetStringField(TEXT("attained"),Rank.AttainedRankId.ToString());
        Value->SetNumberField(TEXT("attained_level"),Rank.AttainedLevel); Value->SetStringField(TEXT("effective"),Rank.EffectiveRankId.ToString());
        Value->SetNumberField(TEXT("effective_level"),Rank.EffectiveLevel); Value->SetStringField(TEXT("peak"),Rank.PeakRankId.ToString());
        Self->SetObjectField(TEXT("rank"),Value);
    }
    TArray<FOGKnowledgeFactRecord> Knowledge;
    if (!Store.ListKnowledgeFactsByOwner(Subject,Knowledge,Error)) return false;
    TArray<TSharedPtr<FJsonValue>> KnowledgeValues;
    for (const auto& Fact:Knowledge)
    {
        bool Available=false;
        if (Fact.LearnedWorldTick>Tick || Fact.BeliefState==TEXT("unavailable")) continue;
        if (!FOGSharedWorldStateService(Store).VerifyKnowledgeEvidence(Fact,Tick,Available,Error)) return false;
        if (!Available) continue;
        auto Value=MakeShared<FJsonObject>(); Value->SetStringField(TEXT("key"),Fact.FactKey.ToString());
        Value->SetStringField(TEXT("subject_id"),Fact.SubjectEntityId.ToString()); Value->SetStringField(TEXT("source_event_id"),Fact.SourceEventId.ToString());
        Value->SetStringField(TEXT("belief_state"),Fact.BeliefState.ToString()); Value->SetNumberField(TEXT("confidence_bps"),Fact.ConfidenceBps);
        KnowledgeValues.Add(MakeShared<FJsonValueObject>(Value));
    }
    Self->SetArrayField(TEXT("knowledge"),KnowledgeValues);
    TArray<FOGSemanticMemoryRecord> Memories;
    if (!FOGCharacterWorldStateService::ReadAccessibleMemories(Store,Subject,Tick,Memories,Error)) return false;
    TArray<TSharedPtr<FJsonValue>> MemoryValues;
    for (const auto& Memory:Memories)
    {
        TSharedPtr<FJsonObject> Value;
        if (!DevelopmentObject(Memory.StateJson,Value,Error)) return false;
        Value->SetStringField(TEXT("memory_id"),Memory.MemoryId.ToString()); Value->SetStringField(TEXT("type"),Memory.MemoryTypeId.ToString());
        Value->SetStringField(TEXT("source_event_id"),Memory.SourceEventId.ToString()); Value->SetNumberField(TEXT("salience_bps"),Memory.SalienceBps);
        MemoryValues.Add(MakeShared<FJsonValueObject>(Value));
    }
    Self->SetArrayField(TEXT("memories"),MemoryValues);
    auto History=MakeShared<FJsonObject>(); Out->SetObjectField(TEXT("history"),History);
    for (FName Type:Rule.RelevantHistoricalEventTypes)
    {
        FOGWorldEventCursor Cursor; TArray<TSharedPtr<FJsonValue>> Witnesses;
        for (;;)
        {
            TArray<FOGWorldEvent> Events; FOGWorldEventCursor Next;
            if (!Store.ListWorldEventsPage(Subject,Type,false,128,Cursor,Events,Next,Error)) return false;
            for (const auto& Event:Events)
            {
                if (Event.WorldTick>Tick || !Mentions(Event,Subject)) continue;
                TSharedPtr<FJsonObject> Value;
                if (!DevelopmentObject(Event.PayloadJson,Value,Error)) return false;
                Value->SetStringField(TEXT("event_id"),Event.EventId.ToString()); PutInteger(Value,TEXT("world_tick"),Event.WorldTick);
                Witnesses.Add(MakeShared<FJsonValueObject>(Value));
            }
            if (!Next.EventId.IsValid()) break;
            if (Next.EventId==Cursor.EventId) { Error=TEXT("Personal World history pagination failed to advance."); return false; }
            Cursor=Next;
        }
        History->SetArrayField(Type.ToString(),Witnesses);
    }
    return true;
}
bool ReadCommittedComposition(const IOGWorldStore& Store,const FOGEntityId& Subject,const FString& Json,
    int64 Tick,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    if (!DevelopmentObject(Json,Out,Error)) return false;
    if (!Out->HasField(TEXT("native_contributions"))) return true;
    FOGEntityId Receipt;
    if (!Id(Out,TEXT("composition_receipt_id"),Receipt)) { Error=TEXT("Personal World composition has no canonical receipt."); return false; }
    bool Found=false; FOGWorldEvent Event; TSharedPtr<FJsonObject> Payload;
    const TArray<TSharedPtr<FJsonValue>>* Operations=nullptr;
    if (!Store.TryReadWorldEvent(Receipt,Found,Event,Error)) return false;
    if (!Found || Event.EventType!=TEXT("character.advancement_applied") || Event.PrimaryEntity!=Subject || Event.WorldTick>Tick ||
        !Read(Event.PayloadJson,Payload,Error) || !Payload->TryGetArrayField(TEXT("operations"),Operations))
    { Error=TEXT("The personal World has no corresponding committed canonical development."); return false; }
    for (const auto& Value:*Operations)
    {
        auto Operation=Value && Value->Type==EJson::Object?Value->AsObject():nullptr;
        const TSharedPtr<FJsonObject>* Recorded=nullptr;
        if (Operation && Operation->TryGetObjectField(TEXT("composition"),Recorded) && Write(*Recorded)==Write(Out)) return true;
    }
    Error=TEXT("The retained personal World differs from its actual committed synthesis."); return false;
}
}

bool UOGPersonalWorldSynthesisDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || Contributions.IsEmpty())
    { Error=TEXT("Personal World synthesis requires actual sourced low-level laws and operations."); return false; }
    TSet<FOGContentId> Ids;
    for (const auto& C:Contributions)
    {
        if (!C.ContributionId.IsValid() || Ids.Contains(C.ContributionId) || C.Priority.SourceRuleId!=C.ContributionId ||
            !FOGStrategicRuleExecution::ValidatePredicate(C.QualificationJson,Error) ||
            (!C.NativeDefinition.Id.IsEmpty() && (!NativeRef(C.NativeDefinition) ||
                (C.NativeRole!=TEXT("active") && C.NativeRole!=TEXT("passive") && C.NativeRole!=TEXT("ultimate")))) ||
            (C.NativeDefinition.Id.IsEmpty() && C.Capabilities.IsEmpty()))
        { if (Error.IsEmpty()) Error=TEXT("Personal World contributions require unique causal rules and actual native capabilities."); return false; }
        Ids.Add(C.ContributionId);
        for (const auto& R:C.Resources)
            if (!NativeRef(R) || R.System!=TEXT("combat_resource"))
            { Error=TEXT("Personal World resources require exact native combat-resource definitions."); return false; }
        for (FName Capability:C.Capabilities)
            if (Capability.IsNone()) { Error=TEXT("Personal World capability claims cannot be empty."); return false; }
    }
    for (FName Type:RelevantHistoricalEventTypes)
        if (Type.IsNone()) { Error=TEXT("Personal World history requires actual named canonical event types."); return false; }
    return true;
}

void UOGPersonalWorldSynthesisDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& C:Contributions)
    { if (C.NativeDefinition.Id.IsValid()) Out.Add(C.NativeDefinition); Out.Append(C.Resources); }
}

bool FOGPersonalWorldSynthesisService::Apply(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGCharacterAdvancementRequest& Request,const FOGContentId& Profile,
    const FOGEntityId& Qualification,const FOGEntityId& Receipt,int64 Tick,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    Out.Reset();
    if (!Store.IsWriteTransactionActive()) { Error=TEXT("Personal World synthesis belongs to the actual development transaction."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Rule=Library?Cast<UOGPersonalWorldSynthesisDefinition>(Library->Resolve(UOGPersonalWorldSynthesisDefinition::SystemId(),Profile)):nullptr;
    if (!Rule || !Rule->ValidateDefinition(Error)) { if (Error.IsEmpty()) Error=TEXT("The authored low-level World synthesis grammar is unavailable."); return false; }
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,Error)) return false;
    bool Found=false; FOGProtagonistWorldManifestationStateRecord Previous;
    if (!Store.TryReadProtagonistWorldManifestationState(Request.SubjectId,Found,Previous,Error)) return false;
    if (Found && Previous.UpdatedWorldTick>Tick) { Error=TEXT("Personal World evolution cannot precede its retained identity."); return false; }
    TSharedPtr<FJsonObject> Prior;
    if (!ReadCommittedComposition(Store,Request.SubjectId,Previous.EvolutionStateJson,Tick,Prior,Error)) return false;
    FOGWorldEvent Source; TSharedPtr<FJsonObject> SourcePayload;
    if (!ReadSource(Store,Request,Tick,Source,SourcePayload,Error)) return false;
    TSharedPtr<FJsonObject> Facts;
    if (!BuildPersonalFacts(Store,Request.SubjectId,Tick,*Rule,Prior,SourcePayload,Facts,Error)) return false;
    struct FCandidate { const FOGPersonalWorldContribution* Rule=nullptr; TSharedPtr<FJsonObject> Evidence,Retained; };
    TArray<FCandidate> Candidates;
    const TArray<TSharedPtr<FJsonValue>>* Existing=nullptr; Prior->TryGetArrayField(TEXT("native_contributions"),Existing);
    for (const auto& C:Rule->Contributions)
    {
        auto Context=OGAdvancement::Context(Request,Tick,Facts,Host); bool Matches=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,C.QualificationJson,Context,Matches,Error)) return false;
        TSharedPtr<FJsonObject> Retained;
        if (!Matches && C.bRetainOnceIntegrated && Existing)
            for (const auto& V:*Existing)
            {
                auto R=V->Type==EJson::Object?V->AsObject():nullptr; FString Id;
                if (R && R->TryGetStringField(TEXT("contribution_id"),Id) && FOGContentId(Id)==C.ContributionId)
                { Retained=R; Matches=true; break; }
            }
        if (Matches) Candidates.Add({&C,Context.Evidence,Retained});
    }
    TArray<FCandidate> Selected;
    for (const auto& Candidate:Candidates)
    {
        bool Wins=true;
        if (!Candidate.Rule->ConflictGroup.IsNone())
            for (const auto& Other:Candidates)
            {
                if (Candidate.Rule==Other.Rule || Candidate.Rule->ConflictGroup!=Other.Rule->ConflictGroup ||
                    (Candidate.Rule->bAdditive && Other.Rule->bAdditive)) continue;
                if (FOGRulePriority::Compare(Other.Rule->Priority,Candidate.Rule->Priority)>0) { Wins=false; break; }
            }
        if (Wins) Selected.Add(Candidate);
    }
    Selected.Sort([](const auto& A,const auto& B){return A.Rule->ContributionId.ToString()<B.Rule->ContributionId.ToString();});
    if (Selected.IsEmpty()) { Error=TEXT("The actual personal history does not yet support an executable World expression."); return false; }
    auto Composition=MakeShared<FJsonObject>(); FOGEntityId PersonalId;
    if (!Id(Prior,TEXT("personal_world_id"),PersonalId,false)) return false;
    if (!PersonalId.IsValid()) PersonalId=StableId(TEXT("personal_world_identity"),Request.SubjectId.ToString());
    Composition->SetStringField(TEXT("personal_world_id"),PersonalId.ToString());
    Composition->SetStringField(TEXT("composition_receipt_id"),Receipt.ToString());
    Composition->SetStringField(TEXT("synthesis_definition_id"),Profile.ToString());
    Composition->SetStringField(TEXT("qualification_receipt_id"),Qualification.ToString());
    FString PriorReceipt; Prior->TryGetStringField(TEXT("composition_receipt_id"),PriorReceipt);
    Composition->SetStringField(TEXT("previous_composition_receipt_id"),PriorReceipt);
    PutInteger(Composition,TEXT("world_tick"),Tick); Composition->SetObjectField(TEXT("definition_provenance"),Provenance);
    TArray<TSharedPtr<FJsonValue>> Values;
    for (const auto& Candidate:Selected)
    {
        const auto& C=*Candidate.Rule; TSharedPtr<FJsonObject> Value;
        if (Candidate.Retained)
        {
            if (!Read(Write(Candidate.Retained),Value,Error)) return false;
            Value->SetBoolField(TEXT("retained_personal_achievement"),true);
        }
        else
        {
            Value=MakeShared<FJsonObject>(); Value->SetStringField(TEXT("contribution_id"),C.ContributionId.ToString());
            Value->SetStringField(TEXT("role"),C.NativeRole.ToString());
            if (C.NativeDefinition.Id.IsValid()) Value->SetObjectField(TEXT("native_definition"),ReferenceJson(C.NativeDefinition));
            TArray<TSharedPtr<FJsonValue>> Resources,Capabilities;
            for (const auto& R:C.Resources) Resources.Add(MakeShared<FJsonValueObject>(ReferenceJson(R)));
            for (FName Capability:C.Capabilities) Capabilities.Add(MakeShared<FJsonValueString>(Capability.ToString()));
            Value->SetArrayField(TEXT("resources"),Resources); Value->SetArrayField(TEXT("capabilities"),Capabilities);
            Value->SetObjectField(TEXT("personal_proof"),Candidate.Evidence); Value->SetStringField(TEXT("source_event_id"),Request.SourceEventId.ToString());
        }
        Values.Add(MakeShared<FJsonValueObject>(Value));
    }
    Composition->SetArrayField(TEXT("native_contributions"),Values);
    auto Next=Previous; Next.OwnerEntityId=Request.SubjectId;
    if (!Found) Next.UnlockedWorldTick=Tick;
    Next.ExpressionProfileId=Profile; Next.UpdatedWorldTick=Tick; Next.EvolutionStateJson=Write(Composition);
    auto Origin=MakeShared<FJsonObject>(); Origin->SetStringField(TEXT("personal_world_id"),PersonalId.ToString());
    Origin->SetStringField(TEXT("qualification_receipt_id"),Qualification.ToString());
    Origin->SetStringField(TEXT("source_event_id"),Request.SourceEventId.ToString());
    Origin->SetObjectField(TEXT("definition_provenance"),Provenance); Next.ProvenanceStateJson=Write(Origin);
    if (!FOGHigherOrderProgressionService(Store,Host).UnlockOrEvolveProtagonistWorldManifestation(Next,Error)) return false;
    Out=Composition; return true;
}

bool FOGPersonalWorldSynthesisService::ReadIntegrations(const IOGWorldStore& Store,const FOGEntityId& Subject,int64 Tick,
    TArray<FOGNativeLearnedSkillIntegration>& Out,TArray<FName>& Capabilities,FString& Error)
{
    Out.Reset(); Capabilities.Reset(); bool Found=false; FOGProtagonistWorldManifestationStateRecord Personal;
    if (!Store.TryReadProtagonistWorldManifestationState(Subject,Found,Personal,Error)) return false;
    if (!Found) return true;
    if (Personal.UnlockedWorldTick>Tick || Personal.UpdatedWorldTick>Tick)
    { Error=TEXT("Personal World native expression cannot be borrowed from future state."); return false; }
    TSharedPtr<FJsonObject> Composition;
    if (!ReadCommittedComposition(Store,Subject,Personal.EvolutionStateJson,Tick,Composition,Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Contributions=nullptr;
    if (!Composition->TryGetArrayField(TEXT("native_contributions"),Contributions)) return true;
    FOGEntityId Receipt;
    if (!Id(Composition,TEXT("composition_receipt_id"),Receipt)) return false;
    return ReadReceiptIntegrations(Store,Subject,Receipt,Tick,Out,Capabilities,Error);
}

bool FOGPersonalWorldSynthesisService::ReadReceiptIntegrations(const IOGWorldStore& Store,const FOGEntityId& Subject,
    const FOGEntityId& Receipt,int64 Tick,TArray<FOGNativeLearnedSkillIntegration>& Out,
    TArray<FName>& Capabilities,FString& Error)
{
    Out.Reset(); Capabilities.Reset(); bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(Receipt,Found,Event,Error)) return false;
    TSharedPtr<FJsonObject> Payload,Composition;
    const TArray<TSharedPtr<FJsonValue>>* Operations=nullptr;
    if (!Found || Event.EventType!=TEXT("character.advancement_applied") || Event.PrimaryEntity!=Subject ||
        Event.WorldTick>Tick || !Read(Event.PayloadJson,Payload,Error) || !Payload->TryGetArrayField(TEXT("operations"),Operations))
    { Error=TEXT("The retained personal World source is not an actual committed expression of this individual."); return false; }
    for (const auto& Value:*Operations)
    {
        const auto Operation=Value && Value->Type==EJson::Object?Value->AsObject():nullptr;
        const TSharedPtr<FJsonObject>* Candidate=nullptr;
        if (!Operation || !Operation->TryGetObjectField(TEXT("composition"),Candidate)) continue;
        if (Composition) { Error=TEXT("A personal World receipt cannot declare competing independent compositions."); return false; }
        Composition=*Candidate;
    }
    FOGEntityId RecordedReceipt; FString Profile;
    const TArray<TSharedPtr<FJsonValue>>* Contributions=nullptr;
    if (!Composition || !Id(Composition,TEXT("composition_receipt_id"),RecordedReceipt) || RecordedReceipt!=Receipt ||
        !Composition->TryGetStringField(TEXT("synthesis_definition_id"),Profile) || !FOGContentId(Profile).IsValid() ||
        !Composition->TryGetArrayField(TEXT("native_contributions"),Contributions))
    { Error=TEXT("The personal World receipt has no exact native composition and source grammar."); return false; }
    for (const auto& Value:*Contributions)
    {
        auto C=Value && Value->Type==EJson::Object?Value->AsObject():nullptr;
        if (!C) { Error=TEXT("Personal World retained a malformed native contribution."); return false; }
        const TArray<TSharedPtr<FJsonValue>>* Caps=nullptr;
        if (C->TryGetArrayField(TEXT("capabilities"),Caps))
            for (const auto& Cap:*Caps)
            {
                if (!Cap || Cap->Type!=EJson::String || Cap->AsString().IsEmpty())
                { Error=TEXT("Personal World capability has no actual authored name."); return false; }
                Capabilities.AddUnique(FName(*Cap->AsString()));
            }
        const TSharedPtr<FJsonObject>* Native=nullptr;
        if (!C->TryGetObjectField(TEXT("native_definition"),Native)) continue;
        FOGNativeLearnedSkillIntegration Entry;
        if (!ReferenceFromJson(*Native,Entry.Definition,Error)) return false;
        FString Role;
        if (!C->TryGetStringField(TEXT("role"),Role)) return false;
        Entry.Role=FName(*Role);
        if (Entry.Role!=TEXT("active") && Entry.Role!=TEXT("passive") && Entry.Role!=TEXT("ultimate"))
        { Error=TEXT("Personal World native expression has an unsupported kit role."); return false; }
        Entry.bSelected=true; Entry.SourceDefinitionId=FOGContentId(Profile); Entry.SourceReceiptId=Receipt;
        Entry.SourceDefinitionSystem=UOGPersonalWorldSynthesisDefinition::SystemId();
        const TArray<TSharedPtr<FJsonValue>>* Resources=nullptr;
        if (C->TryGetArrayField(TEXT("resources"),Resources))
            for (const auto& R:*Resources)
            {
                FOGDefinitionReference Ref;
                if (!R || R->Type!=EJson::Object || !ReferenceFromJson(R->AsObject(),Ref,Error) || Ref.System!=TEXT("combat_resource")) return false;
                Entry.Resources.Add(Ref);
            }
        Out.Add(MoveTemp(Entry));
    }
    return true;
}
