// The inquiry, the paid native result, and the issuing effect are separate
// receipts. The actor receives a result only after all three agree. No
// preview ID, retained mechanics or contemplated output is usable as a grant.
namespace ConstructionOutcome
{
using FRows=TArray<TSharedPtr<FJsonValue>>;
FString Text(const FObject& Body,const TCHAR* Key)
{ FString Value; if (Body) Body->TryGetStringField(Key,Value); return Value; }

FObject Child(const FObject& Body,const TCHAR* Key)
{
    const FObject* Value=nullptr;
    return Body && Body->TryGetObjectField(Key,Value) && Value?*Value:FObject();
}

bool Earlier(IOGWorldStore& Store,const FOGEntityId& A,const FOGEntityId& B,FString& Error)
{
    bool Comparable=false,Before=false;
    return Store.WasEventAppendedBefore(A,B,Comparable,Before,Error) && Comparable && Before;
}

bool SameInputs(const FObject& Expected,const FObject& Actual,const TCHAR* Field)
{
    const auto Source=Child(Expected,Field),Recorded=Child(Actual,Field);
    if (!Source || Source->Values.IsEmpty() || !Recorded || Source->Values.Num()!=Recorded->Values.Num()) return false;
    for (const auto& Pair:Source->Values)
    {
        const FRows *Selected=nullptr,*Used=nullptr;
        if (!Pair.Value || !Pair.Value->TryGetArray(Selected) || !Selected ||
            !Recorded->TryGetArrayField(Pair.Key,Used) || !Used || Used->Num()!=Selected->Num()) return false;
        for (int32 Index=0;Index<Selected->Num();++Index)
        {
            const auto& Left=(*Selected)[Index]; const auto& Right=(*Used)[Index];
            if (!Left || !Right || Left->Type!=EJson::String || Right->Type!=EJson::String ||
                Left->AsString()!=Right->AsString() || !FOGContentId(Left->AsString()).IsValid()) return false;
        }
    }
    return true;
}

bool Preview(IOGWorldStore& Store,const FOGWorldEvent& Parent,const FObject& Body,bool Domain,
    FObject& Out,FString& Error)
{
    const FString Kind=Domain?TEXT("domain"):TEXT("development");
    const auto Inquiry=Id(Body,TEXT("construction_inquiry_id")),Job=Id(Body,TEXT("job_id")),Cause=Id(Body,TEXT("source_event_id"));
    const FString Node=Text(Body,TEXT("node_id"));
    FOGWorldEvent Event; FObject Feedback;
    if (!ReadReceipt(Store,Inquiry,Parent.PrimaryEntity,FName(*(TEXT("intelligence.")+Kind+TEXT("_inquired"))),
        Parent.WorldTick,Event,Feedback,Error)) return false;
    const auto Evidence=Child(Feedback,TEXT("construction_evidence")),Request=Child(Feedback,TEXT("request"));
    const FString Stamp=Text(Feedback,TEXT("context_stamp"));
    bool Applied=true,Granted=true,Fallback=true;
    const FRows *Results=nullptr,*Requests=nullptr;
    if (!Cause.IsValid() || !Parent.RelatedEntities.Contains(Cause) || Node.IsEmpty() || Stamp.IsEmpty() ||
        Parent.bChronicleEligible || Event.bChronicleEligible || !Event.RelatedEntities.Contains(Cause) ||
        !Event.RelatedEntities.Contains(Job) || !Event.RelatedEntities.Contains(Id(Body,TEXT("thread_id"))) ||
        Id(Feedback,TEXT("job_id"))!=Job || Id(Request,TEXT("job_id"))!=Job ||
        Text(Request,TEXT("context_stamp"))!=Stamp ||
        Text(Feedback,TEXT("schema"))!=TEXT("noworld.intelligence-")+Kind+TEXT("-feedback.v1") ||
        Text(Feedback,TEXT("world_tick_exact"))!=LexToString(Event.WorldTick) ||
        Inquiry!=Stable(Job.ToString()+TEXT(":")+Kind+TEXT("-inquiry:")+Stamp) ||
        !Body->TryGetBoolField(TEXT("deterministic_fallback"),Fallback) || Fallback ||
        Text(Body,TEXT("construction_proposal_digest")).IsEmpty() || Text(Body,TEXT("construction_critic_digest")).IsEmpty() ||
        !Feedback->TryGetBoolField(TEXT("gameplay_applied"),Applied) || Applied ||
        !Evidence || !Evidence->TryGetBoolField(TEXT("acquisition_granted"),Granted) || Granted ||
        !Evidence->TryGetArrayField(TEXT("candidates"),Results) || !Results ||
        !Request || !Request->TryGetArrayField(TEXT("candidates"),Requests) || !Requests ||
        !Earlier(Store,Cause,Inquiry,Error) || !Earlier(Store,Inquiry,Parent.EventId,Error)) return false;
    const auto Unique=[&](const FRows& Rows,FObject& Match)
    {
        for (const auto& Row:Rows)
        {
            if (!Row || Row->Type!=EJson::Object) return false;
            if (Text(Row->AsObject(),TEXT("id"))!=Node) continue;
            if (Match || Text(Row->AsObject(),TEXT("operator"))!=Text(Body,TEXT("operator_id"))) return false;
            Match=Row->AsObject();
        }
        return Match.IsValid();
    };
    FObject Selected;
    bool Qualified=false;
    return Unique(*Requests,Selected) && Unique(*Results,Out) &&
        Out->TryGetBoolField(TEXT("qualified_now"),Qualified) && Qualified;
}

bool Developed(IOGWorldStore& Store,const FOGWorldEvent& Parent,const FOGEntityId& Source,
    const FOGEntityId& Request,const FObject& Payload,const FObject& Reviewed,
    bool Visible,const FObject& Output,FString& Error)
{
    const auto Actor=Parent.PrimaryEntity;
    const auto Qualification=Stable(TEXT("character_advancement_qualification:")+Request.ToString());
    FOGWorldEvent Applied,Qualified; FObject Result,Proof;
    if (!ReadReceipt(Store,Request,Actor,TEXT("character.advancement_applied"),Parent.WorldTick,Applied,Result,Error) ||
        !ReadReceipt(Store,Qualification,Actor,TEXT("character.advancement_qualified"),Parent.WorldTick,Qualified,Proof,Error)) return false;
    const auto Definition=Text(Payload,TEXT("definition_id"));
    if (!FOGContentId(Definition).IsValid() || Text(Reviewed,TEXT("definition_id"))!=Definition ||
        Id(Reviewed,TEXT("source_event_id"))!=Source || Id(Payload,TEXT("source_event_id"))!=Source ||
        Id(Payload,TEXT("subject_id"))!=Actor || Id(Result,TEXT("qualification_receipt_id"))!=Qualification ||
        Applied.WorldTick!=Parent.WorldTick || Qualified.WorldTick!=Applied.WorldTick ||
        !Applied.RelatedEntities.Contains(Qualification) || !Applied.RelatedEntities.Contains(Source) ||
        !Qualified.RelatedEntities.Contains(Source) || !Earlier(Store,Parent.EventId,Qualification,Error)) return false;
    for (const auto& Entry:{Proof,Result,Child(Result,TEXT("request"))})
        if (Id(Entry,TEXT("actor_id"))!=Actor || Id(Entry,TEXT("subject_id"))!=Actor ||
            Id(Entry,TEXT("source_event_id"))!=Source || Text(Entry,TEXT("definition_id"))!=Definition ||
            !SameInputs(Payload,Entry,TEXT("skill_input_sequences"))) return false;
    const FRows *Operations=nullptr,*Trials=nullptr;
    if (!Result->TryGetArrayField(TEXT("operations"),Operations) || !Operations || Operations->IsEmpty() ||
        !Reviewed->TryGetArrayField(TEXT("constructions"),Trials) || !Trials || Trials->Num()!=Operations->Num()) return false;
    FRows Skills;
    FOGEntityId Prior=Qualification;
    for (int32 Index=0;Index<Operations->Num();++Index)
    {
        const auto& Row=(*Operations)[Index]; const auto& PreviewRow=(*Trials)[Index];
        if (!Row || Row->Type!=EJson::Object || !PreviewRow || PreviewRow->Type!=EJson::Object) return false;
        const auto Paid=Row->AsObject(),Trial=PreviewRow->AsObject();
        const auto Operation=Stable(TEXT("character_advancement_operation:")+Request.ToString()+TEXT(":")+LexToString(Index));
        const FString Skill=Text(Paid,TEXT("skill_id"));
        FOGWorldEvent Event; FObject Actual; const FRows* Issued=nullptr;
        if (!ReadReceipt(Store,Operation,Actor,TEXT("character.advancement_applied"),Parent.WorldTick,Event,Actual,Error) ||
            Event.WorldTick!=Parent.WorldTick || !Event.RelatedEntities.Contains(Qualification) ||
            !Event.RelatedEntities.Contains(Source) || Id(Actual,TEXT("source_event_id"))!=Qualification ||
            Id(Actual,TEXT("actor_id"))!=Actor || Id(Actual,TEXT("subject_id"))!=Actor ||
            Text(Actual,TEXT("definition_id"))!=Definition || !SameInputs(Payload,Actual,TEXT("skill_input_sequences")) ||
            !Actual->TryGetArrayField(TEXT("operations"),Issued) || !Issued || Issued->Num()!=1 ||
            !(*Issued)[0] || (*Issued)[0]->Type!=EJson::Object || !Earlier(Store,Prior,Operation,Error)) return false;
        for (const auto& Entry:{Paid,(*Issued)[0]->AsObject()})
        {
            const auto Invention=Child(Entry,TEXT("invention"));
            if (Text(Entry,TEXT("kind"))!=TEXT("skill_invention") || Id(Entry,TEXT("operation_id"))!=Operation ||
                !FOGContentId(Skill).IsValid() || Text(Entry,TEXT("skill_id"))!=Skill ||
                Text(Entry,TEXT("id"))!=Text(Trial,TEXT("operation_id")) ||
                Text(Invention,TEXT("schema"))!=TEXT("noworld.skill_invention.v1") ||
                Id(Invention,TEXT("receipt_id"))!=Operation || Id(Invention,TEXT("owner_id"))!=Actor ||
                Id(Invention,TEXT("qualification_receipt_id"))!=Qualification || Id(Invention,TEXT("source_event_id"))!=Source ||
                Text(Invention,TEXT("world_tick"))!=LexToString(Event.WorldTick) ||
                Text(Invention,TEXT("advancement_definition_id"))!=Definition ||
                Text(Invention,TEXT("operation_id"))!=Text(Entry,TEXT("id")) ||
                Text(Invention,TEXT("grammar_id"))!=Text(Trial,TEXT("grammar_id")) ||
                Text(Invention,TEXT("skill_id"))!=Skill) return false;
        }
        Prior=Operation;
        if (Visible) Skills.Add(MakeShared<FJsonValueString>(Skill));
    }
    if (!Earlier(Store,Prior,Request,Error)) return false;
    if (Visible) Output->SetArrayField(TEXT("developed_skill_ids"),Skills);
    return true;
}

bool Constructed(IOGWorldStore& Store,const FOGWorldEvent& Parent,const FOGEntityId& Request,
    const FObject& Payload,const FObject& Reviewed,bool Visible,int64 Tick,const FObject& Output,FString& Error)
{
    const auto Actor=Parent.PrimaryEntity,Core=Id(Payload,TEXT("core_id"));
    const FString Operation=Text(Payload,TEXT("definition_id"));
    FOGWorldEvent Applied; FObject Result;
    if (!ReadReceipt(Store,Request,Core,TEXT("domain_core.operation_resolved"),Parent.WorldTick,Applied,Result,Error)) return false;
    const auto Proof=Child(Result,TEXT("concept_construction"));
    const FString Concept=Text(Result,TEXT("result_concept_id"));
    if (!Core.IsValid() || !Parent.RelatedEntities.Contains(Core) || Applied.WorldTick!=Parent.WorldTick ||
        !Applied.RelatedEntities.Contains(Actor) || Id(Reviewed,TEXT("core_id"))!=Core ||
        Id(Result,TEXT("ruler_id"))!=Actor || Id(Result,TEXT("core_id"))!=Core ||
        !FOGContentId(Operation).IsValid() || Text(Reviewed,TEXT("operation_id"))!=Operation ||
        Text(Result,TEXT("operation_id"))!=Operation || Id(Result,TEXT("target_id")).IsValid() ||
        Text(Proof,TEXT("schema"))!=TEXT("noworld.domain_concept_construction.v1") ||
        Id(Proof,TEXT("receipt_id"))!=Request || Text(Proof,TEXT("world_tick"))!=LexToString(Applied.WorldTick) ||
        Text(Proof,TEXT("constructor_id"))!=Text(Reviewed,TEXT("constructor_id")) ||
        !FOGContentId(Concept).IsValid() || Text(Proof,TEXT("concept_id"))!=Concept) return false;
    for (const auto& Entry:{Child(Result,TEXT("construction_request")),Child(Proof,TEXT("request"))})
        if (Id(Entry,TEXT("actor_id"))!=Actor || Id(Entry,TEXT("core_id"))!=Core ||
            Id(Entry,TEXT("target_id")).IsValid() || Text(Entry,TEXT("operation_id"))!=Operation ||
            !SameInputs(Payload,Entry,TEXT("concept_inputs"))) return false;
    // Proof of historical execution is not current access to a lost,
    // absorbed or foreign Core. Recheck the very same control policy.
    if (Visible)
    {
        bool Found=false,Allowed=false; FOGDomainCoreRecord Live;
        if (!Store.TryReadDomainCore(Core,Found,Live,Error)) return false;
        if (Found && Live.CoreId==Core && Live.CreatedWorldTick>=0 && Live.CreatedWorldTick<=Parent.WorldTick &&
            !FOGIntelligenceDomainConceptContext::CanInspect(Store,Actor,Live,Tick,Allowed,Error)) return false;
        if (Allowed)
        {
            Output->SetStringField(TEXT("core_id"),Core.ToString());
            Output->SetStringField(TEXT("acquired_concept_id"),Concept);
        }
    }
    return true;
}

bool Read(IOGWorldStore& Store,const FOGWorldEvent& Parent,const FObject& Body,const FOGWorldEvent& Effect,
    const FObject& Details,const FOGEntityId& Request,const FString& Kind,bool Author,int64 Tick,FObject& Out,FString& Error)
{
    const bool Domain=Kind==TEXT("domain_operation");
    if ((!Domain && Kind!=TEXT("character_advancement")) || Request!=Stable(Effect.EventId.ToString()+TEXT(":request")) ||
        !Earlier(Store,Parent.EventId,Request,Error) || !Earlier(Store,Request,Effect.EventId,Error)) return false;
    FObject Payload,Reviewed;
    if (!Parse(Text(Details,TEXT("authored_payload")),Payload,Error) || !Preview(Store,Parent,Body,Domain,Reviewed,Error)) return false;
    const FRows* Created=nullptr;
    const auto Issued=Domain?Id(Payload,TEXT("core_id")):Parent.PrimaryEntity;
    if (!Issued.IsValid() || !Effect.RelatedEntities.Contains(Issued) ||
        !Details->TryGetArrayField(TEXT("created_entity_ids"),Created) || !Created || Created->Num()!=1 ||
        !(*Created)[0] || (*Created)[0]->Type!=EJson::String || (*Created)[0]->AsString()!=Issued.ToString()) return false;
    const auto Life=Id(Body,TEXT("construction_life_id"));
    if (!Life.IsValid()) return false;
    bool Visible=false;
    if (!Author)
    {
        FOGWorldIndividualView View;
        if (!FOGCharacterWorldStateService::ReadIndividualAt(Store,Parent.PrimaryEntity,Tick,View,Error)) return false;
        Visible=View.EntityId==Parent.PrimaryEntity && View.LifeId==Life && View.bAvailable;
    }
    Out=MakeShared<FJsonObject>();
    const bool Paid=Domain?
        Constructed(Store,Parent,Request,Payload,Reviewed,Visible,Tick,Out,Error):
        Developed(Store,Parent,Id(Body,TEXT("source_event_id")),Request,Payload,Reviewed,Visible,Out,Error);
    if (!Paid) return false;
    Out->SetStringField(TEXT("schema"),TEXT("noworld.realized-invention.v1"));
    Out->SetStringField(TEXT("effect_kind"),Kind);
    Out->SetStringField(TEXT("settled_receipt_id"),Request.ToString());
    Out->SetBoolField(TEXT("fully_succeeded"),true);
    Out->SetBoolField(TEXT("terminal"),true);
    Out->SetBoolField(TEXT("historical_output_not_a_current_grant"),true);
    return true;
}
}
