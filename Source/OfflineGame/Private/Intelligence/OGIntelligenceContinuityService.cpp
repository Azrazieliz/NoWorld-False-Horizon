#include "Intelligence/OGIntelligenceContinuityService.h"
#include "Intelligence/OGIntelligenceService.h"
#include "Intelligence/OGIntelligenceOutcomeFeedback.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
FString Encode(const FObject& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
FOGEntityId Stable(const FString& Text)
{ FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,Guid); return FOGEntityId(Guid); }
FOGEntityId NoteId(const FOGEntityId& Thread,const FString& Key)
{ return Stable(TEXT("noworld:intelligence:continuity:")+Thread.ToString()+TEXT(":")+Key); }
FOGEntityId Id(const FObject& Object,const TCHAR* Field)
{ FString Text; FGuid Guid; return Object->TryGetStringField(Field,Text) && FGuid::Parse(Text,Guid)?FOGEntityId(Guid):FOGEntityId(); }
bool Token(const FString& Text)
{
    if (Text.IsEmpty() || Text.Len()>128) return false;
    for (TCHAR C:Text) if (!FChar::IsAlnum(C) && C!='_' && C!='-' && C!='.') return false;
    return true;
}
bool Read(IOGWorldStore& Store,const FOGEntityId& Entity,FObject& Out,bool& Found,FString& Error,
    int64* Updated=nullptr,bool bVerify=true)
{
    FName Kind; FString Text; int64 EntityRevision=0;
    if (!Store.TryReadEntity(Entity,Found,Kind,Text,EntityRevision,Error)) return false;
    if (Updated) *Updated=0;
    if (!Found) { Out=MakeShared<FJsonObject>(); return true; }
    if (Kind!=TEXT("intelligence_continuity") || !UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) || !Out)
    { if (Error.IsEmpty()) Error=TEXT("The intelligence continuity record lost its canonical identity."); return false; }
    // The entity revision is an incrementing counter, not a World tick.
    FString UpdatedTick; int64 Tick=0;
    if (!Out->TryGetStringField(TEXT("updated_tick"),UpdatedTick) || !LexTryParseString(Tick,*UpdatedTick) ||
        Tick<0 || UpdatedTick!=LexToString(Tick))
    { Error=TEXT("Private continuity requires an exact retained update tick."); return false; }
    if (Updated) *Updated=Tick;
    if (!bVerify) return true;
    const auto Thread=Id(Out,TEXT("thread_id")),Actor=Id(Out,TEXT("perspective_id"));
    const auto Revision=Id(Out,TEXT("revision_id")),Job=Id(Out,TEXT("source_job_id"));
    bool Truth=true,Disclosure=true,Exists=false; FString Schema,Key;
    FOGWorldEvent Receipt;
    if (!Thread.IsValid() || !Actor.IsValid() || !Revision.IsValid() || !Job.IsValid() ||
        !Out->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.intelligence-continuity-note.v1") ||
        !Out->TryGetStringField(TEXT("key"),Key) || !Token(Key) || NoteId(Thread,Key)!=Entity ||
        !Out->TryGetBoolField(TEXT("canonical_truth"),Truth) || Truth ||
        !Out->TryGetBoolField(TEXT("player_disclosure"),Disclosure) || Disclosure ||
        !Store.TryReadWorldEvent(Revision,Exists,Receipt,Error) || !Exists ||
        Receipt.EventType!=TEXT("intelligence.continuity_revised") || Receipt.PrimaryEntity!=Actor ||
        Receipt.WorldTick!=Tick || Receipt.bChronicleEligible || !Receipt.RelatedEntities.Contains(Thread) ||
        !Receipt.RelatedEntities.Contains(Entity) || !Receipt.RelatedEntities.Contains(Job) ||
        Receipt.PayloadJson!=Text)
    { if (Error.IsEmpty()) Error=TEXT("The private interpretation no longer matches its immutable revision receipt."); return false; }
    return true;
}
bool Keys(const FObject& Object,const TSet<FString>& Allowed,FString& Error)
{
    for (const auto& Pair:Object->Values) if (!Allowed.Contains(Pair.Key))
    { Error=TEXT("Continuity contains an unsupported field: ")+Pair.Key; return false; }
    return true;
}
bool Assessment(IOGWorldStore& Store,const UOGIntelligenceDefinition& Definition,const FOGIntelligenceContinuityRule& Rule,
    const FOGStrategicRuleContext& Context,FObject& Out,FString& Error)
{
    Out=MakeShared<FJsonObject>(); Out->SetBoolField(TEXT("canonical_truth"),false);
    if (Definition.Perspective==EOGIntelligencePerspective::Individual)
    {
        // A hidden truth predicate may not leak through a one-bit evaluation.
        // Individuals receive their actual beliefs/evidence, never an author's
        // answer about whether an unresolved interpretation is really true.
        Out->SetStringField(TEXT("status"),TEXT("individual_interpretation")); return true;
    }
    bool Supported=false,Contradicted=false,Resolved=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Rule.SupportedJson,Context,Supported,Error) ||
        !FOGStrategicRuleExecution::Evaluate(Store,Rule.ContradictedJson,Context,Contradicted,Error) ||
        !FOGStrategicRuleExecution::Evaluate(Store,Rule.ResolvedJson,Context,Resolved,Error)) return false;
    Out->SetBoolField(TEXT("supported"),Supported); Out->SetBoolField(TEXT("contradicted"),Contradicted);
    Out->SetBoolField(TEXT("resolved"),Resolved);
    Out->SetStringField(TEXT("status"),Supported && Contradicted?TEXT("inconsistent"):
        Contradicted?TEXT("contradicted"):Resolved?TEXT("resolved"):Supported?TEXT("supported"):TEXT("unresolved"));
    return true;
}
FOGStrategicRuleContext NoteContext(const FOGStrategicRuleContext& Base,const FObject& State)
{
    auto Result=Base; Result.SubjectId=Id(State,TEXT("subject_id")); Result.TargetId=Id(State,TEXT("target_id"));
    Result.Bindings.Add(TEXT("subject"),Result.SubjectId); Result.Bindings.Add(TEXT("target"),Result.TargetId);
    Result.Evidence=MakeShared<FJsonObject>(); return Result;
}
#include "OGIntelligenceCausalCourse.inl"
}

bool FOGIntelligenceContinuityService::Project(const UOGIntelligenceDefinition& Definition,const FString& SourceFingerprint,
    const FOGEntityId& Thread,const FOGStrategicRuleContext& Context,FObject& Out,FString& Error) const
{
    Out=MakeShared<FJsonObject>();
    if (!Thread.IsValid() || !Context.ActorId.IsValid() || Definition.MaximumContinuityEntries<=0)
    { Error=TEXT("The private projection requires its actual thread, perspective and positive working allowance."); return false; }
    // Page the persistent keys, retaining only this thread's highest-priority
    // addresses. Reopen and verify full receipt contents only for those in view.
    struct FRow { FOGEntityId Id; int64 Tick=0; bool bActiveCourse=false; };
    const auto Older=[](const FRow& A,const FRow& B)
    {
        if (A.bActiveCourse!=B.bActiveCourse) return B.bActiveCourse;
        return A.Tick==B.Tick ? A.Id.ToString()>B.Id.ToString() : A.Tick<B.Tick;
    };
    TArray<FRow> Rows; FOGEntityId Cursor; bool Truncated=false;
    for (;;)
    {
        TArray<FOGEntityId> Page; FOGEntityId Next;
        if (!Store.ListEntityIdsByKindPage(TEXT("intelligence_continuity"),Cursor,128,Page,Next,Error)) return false;
        for (const auto& Entity:Page)
        {
            FRow Row; Row.Id=Entity; FObject State; bool Found=false;
            if (!Read(Store,Entity,State,Found,Error,&Row.Tick,false)) return false;
            if (!Found || Id(State,TEXT("thread_id"))!=Thread || Id(State,TEXT("perspective_id"))!=Context.ActorId ||
                Row.Tick>Context.WorldTick) continue;
            const FObject* CourseData=nullptr; FString Disposition,Fingerprint;
            Row.bActiveCourse=State->TryGetStringField(TEXT("definition_fingerprint"),Fingerprint) &&
                Fingerprint==SourceFingerprint && State->TryGetObjectField(TEXT("course"),CourseData) && CourseData &&
                (*CourseData)->TryGetStringField(TEXT("disposition"),Disposition) && Disposition==TEXT("active");
            if (Rows.Num()>=Definition.MaximumContinuityEntries)
            {
                Truncated=true;
                if (!Older(Rows.HeapTop(),Row)) continue;
                Rows.HeapPopDiscard(Older,EAllowShrinking::No);
            }
            Rows.HeapPush(MoveTemp(Row),Older);
        }
        if (!Next.IsValid()) break;
        if (Page.IsEmpty() || Next!=Page.Last() || (Cursor.IsValid() && Next.ToString()<=Cursor.ToString()))
        { Error=TEXT("The continuity page did not advance to its last retained identity."); return false; }
        Cursor=Next;
    }
    Rows.Sort([&](const FRow& A,const FRow& B){return Older(B,A);});
    TArray<TSharedPtr<FJsonValue>> Notes;
    int32 RemainingStages=Definition.MaximumPlanNodes;
    for (const auto& Row:Rows)
    {
        auto Item=MakeShared<FJsonObject>(); FObject State; bool Found=false; int64 Tick=0;
        if (!Read(Store,Row.Id,State,Found,Error,&Tick) || !Found || Tick!=Row.Tick ||
            Id(State,TEXT("thread_id"))!=Thread || Id(State,TEXT("perspective_id"))!=Context.ActorId)
        { if (Error.IsEmpty()) Error=TEXT("Private continuity changed during projection."); return false; }
        for (const TCHAR* Key:{TEXT("key"),TEXT("rule_id"),TEXT("kind"),TEXT("interpretation"),TEXT("revision_id"),
            TEXT("subject_id"),TEXT("target_id"),TEXT("evidence_event_ids"),TEXT("links"),TEXT("assessment"),TEXT("created_tick"),TEXT("updated_tick")})
            if (const auto* Value=State->Values.Find(Key)) Item->SetField(Key,*Value);
        FString Fingerprint,RuleId;
        State->TryGetStringField(TEXT("definition_fingerprint"),Fingerprint); State->TryGetStringField(TEXT("rule_id"),RuleId);
        const auto* Rule=Definition.ContinuityRules.FindByPredicate([&](const auto& R){return R.RuleId==FName(*RuleId);});
        if (Rule && Fingerprint==SourceFingerprint)
        {
            FObject Current;
            if (!Assessment(Store,Definition,*Rule,NoteContext(Context,State),Current,Error)) return false;
            Item->SetObjectField(TEXT("current_assessment"),Current);
            const FObject* Stored=nullptr;
            const TArray<TSharedPtr<FJsonValue>>* Stages=nullptr;
            if (State->TryGetObjectField(TEXT("course"),Stored) && Stored && (*Stored)->TryGetArrayField(TEXT("stages"),Stages))
            {
                if (Stages->Num()>RemainingStages)
                {
                    Item->SetBoolField(TEXT("course_projection_deferred"),true);
                    Truncated=true;
                }
                else RemainingStages-=Stages->Num();
            }
            if (!Item->HasField(TEXT("course_projection_deferred")) &&
                !Course::Project(Store,Definition,State,Thread,Context.ActorId,Context.WorldTick,Item,Error)) return false;
        }
        else Item->SetBoolField(TEXT("historical_assessment_only"),true);
        Item->SetBoolField(TEXT("canonical_truth"),false); Notes.Add(MakeShared<FJsonValueObject>(Item));
    }
    Out->SetArrayField(TEXT("notes"),Notes); Out->SetBoolField(TEXT("complete"),!Truncated);
    TArray<TSharedPtr<FJsonValue>> Rules;
    for (const auto& Rule:Definition.ContinuityRules)
    {
        auto Entry=MakeShared<FJsonObject>(); Entry->SetStringField(TEXT("id"),Rule.RuleId.ToString());
        Entry->SetStringField(TEXT("kind"),Rule.Kind.ToString()); Entry->SetStringField(TEXT("meaning"),Rule.Meaning.ToString());
        Rules.Add(MakeShared<FJsonValueObject>(Entry));
    }
    Out->SetArrayField(TEXT("rules"),Rules); return true;
}

bool FOGIntelligenceContinuityService::Apply(const FOGIntelligencePreparedJob& P,const FObject& Proposal,
    const FOGStrategicRuleContext& Context,const TMap<FString,FOGEntityId>& AppliedNodes,FString& Error)
{
    const FObject* Continuity=nullptr;
    if (!Proposal->HasField(TEXT("continuity"))) return true;
    if (!Store.IsWriteTransactionActive() || !P.Definition.IsValid() || !Proposal->TryGetObjectField(TEXT("continuity"),Continuity))
    { Error=TEXT("Continuity requires a typed object and its actual owning gameplay transaction."); return false; }
    FString Schema; const TArray<TSharedPtr<FJsonValue>>* Entries=nullptr;
    if (!Keys(*Continuity,{TEXT("schema"),TEXT("entries")},Error) ||
        !(*Continuity)->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.intelligence-continuity.v1") ||
        !(*Continuity)->TryGetArrayField(TEXT("entries"),Entries) || Entries->Num()>P.Definition->MaximumContinuityEntries)
    { if (Error.IsEmpty()) Error=TEXT("Continuity does not implement its admitted version and work envelope."); return false; }
    const FObject* Perspective=nullptr;
    if (!Context.Facts || !Context.Facts->TryGetObjectField(TEXT("perspective"),Perspective)) return false;
    TSet<FString> Participants,AllowedEvidence,EntryKeys,ClaimedNodes;
    int32 RemainingStages=P.Definition->MaximumPlanNodes;
    for (const auto& Value:(*Perspective)->GetArrayField(TEXT("participants")))
        Participants.Add(Value->AsObject()->GetStringField(TEXT("id")));
    AllowedEvidence.Add(P.SourceEventId.ToString());
    for (const auto& Value:(*Perspective)->GetArrayField(TEXT("knowledge")))
        AllowedEvidence.Add(Value->AsObject()->GetStringField(TEXT("source_event")));
    const FObject* Memory=nullptr;
    if ((*Perspective)->TryGetObjectField(TEXT("thread_memory"),Memory))
    {
        const TArray<TSharedPtr<FJsonValue>>* Prior=nullptr;
        if ((*Memory)->TryGetArrayField(TEXT("prior_work"),Prior)) for (const auto& Value:*Prior)
        {
            const auto Work=Value->AsObject();
            for (const TCHAR* Key:{TEXT("source_event_id"),TEXT("settlement_receipt_id")})
            { FString Id; if (Work->TryGetStringField(Key,Id)) AllowedEvidence.Add(Id); }
            const TArray<TSharedPtr<FJsonValue>>* Receipts=nullptr;
            if (Work->TryGetArrayField(TEXT("applied_node_receipts"),Receipts)) for (const auto& Receipt:*Receipts) AllowedEvidence.Add(Receipt->AsString());
        }
    }
    for (const auto& Pair:AppliedNodes) AllowedEvidence.Add(Pair.Value.ToString());
    for (const auto& Value:*Entries)
    {
        FString Key;
        if (!Value || Value->Type!=EJson::Object || !Value->AsObject()->TryGetStringField(TEXT("key"),Key) ||
            !Token(Key) || EntryKeys.Contains(Key))
        { Error=TEXT("Continuity notes require distinct local identities."); return false; }
        EntryKeys.Add(Key);
    }
    for (const auto& Value:*Entries)
    {
        const auto Entry=Value->AsObject(); FString Key,RuleId,Meaning,Subject=P.PerspectiveId.ToString(),Target,Previous;
        if (!Keys(Entry,{TEXT("key"),TEXT("rule_id"),TEXT("interpretation"),TEXT("subject_id"),TEXT("target_id"),
                TEXT("replaces_revision"),TEXT("evidence_event_ids"),TEXT("evidence_nodes"),TEXT("links"),TEXT("course")},Error) ||
            !Entry->TryGetStringField(TEXT("key"),Key) || !Entry->TryGetStringField(TEXT("rule_id"),RuleId) ||
            !Entry->TryGetStringField(TEXT("interpretation"),Meaning) || Meaning.IsEmpty()) return false;
        const auto* Rule=P.Definition->ContinuityRules.FindByPredicate([&](const auto& R){return R.RuleId==FName(*RuleId);});
        if (!Rule || Rule->RuleId.ToString()!=RuleId) { Error=TEXT("The proposed continuity note has no installed epistemic rule."); return false; }
        Entry->TryGetStringField(TEXT("subject_id"),Subject); Entry->TryGetStringField(TEXT("target_id"),Target);
        if (!Participants.Contains(Subject) || (!Target.IsEmpty() && !Participants.Contains(Target)))
        { Error=TEXT("A continuity note refers to a participant outside its actual perspective."); return false; }
        const auto Note=NoteId(P.ThreadId,Key); FObject State; bool Found=false;
        int64 Updated=0;
        if (!Read(Store,Note,State,Found,Error,&Updated)) return false;
        if (Found && (Updated>Context.WorldTick || Id(State,TEXT("thread_id"))!=P.ThreadId ||
            Id(State,TEXT("perspective_id"))!=P.PerspectiveId || State->GetStringField(TEXT("key"))!=Key ||
            (State->HasField(TEXT("course")) && (State->GetStringField(TEXT("subject_id"))!=Subject ||
                State->GetStringField(TEXT("target_id"))!=Target))))
        { Error=TEXT("A continuity interpretation cannot be reassigned to another perspective or course participant."); return false; }
        Entry->TryGetStringField(TEXT("replaces_revision"),Previous);
        FString Current; State->TryGetStringField(TEXT("revision_id"),Current);
        if ((Found && Previous!=Current) || (!Found && !Previous.IsEmpty()))
        { Error=TEXT("A continuity revision must explicitly preserve its actual predecessor."); return false; }
        TArray<TSharedPtr<FJsonValue>> Evidence; TSet<FString> SeenEvidence;
        auto AdmitEvidence=[&](const FString& Text)
        {
            FGuid Guid; bool Exists=false; FOGWorldEvent Event;
            if (!AllowedEvidence.Contains(Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid() ||
                !Store.TryReadWorldEvent(FOGEntityId(Guid),Exists,Event,Error) || !Exists || Event.WorldTick>Context.WorldTick)
            { if (Error.IsEmpty()) Error=TEXT("Continuity evidence must be an actual retained receipt visible to this perspective."); return false; }
            if (!SeenEvidence.Contains(Text)) { SeenEvidence.Add(Text); Evidence.Add(MakeShared<FJsonValueString>(Text)); }
            return true;
        };
        const TArray<TSharedPtr<FJsonValue>>* Sources=nullptr;
        if (Entry->TryGetArrayField(TEXT("evidence_event_ids"),Sources))
            for (const auto& Source:*Sources) { FString Text; if (!Source->TryGetString(Text) || !AdmitEvidence(Text)) return false; }
        if (Entry->TryGetArrayField(TEXT("evidence_nodes"),Sources)) for (const auto& Source:*Sources)
        {
            FString Name; if (!Source->TryGetString(Name)) return false;
            const auto* Receipt=AppliedNodes.Find(Name);
            if (!Receipt || !AdmitEvidence(Receipt->ToString()))
            { if (Error.IsEmpty()) Error=TEXT("Continuity cannot cite a plan node that did not actually execute."); return false; }
        }
        if (Evidence.IsEmpty()) { Error=TEXT("A continuity interpretation needs an actual cause or observed outcome."); return false; }
        TArray<TSharedPtr<FJsonValue>> Links;
        if (Entry->TryGetArrayField(TEXT("links"),Sources)) for (const auto& Source:*Sources)
        {
            FString Other,Relationship;
            if (!Source || Source->Type!=EJson::Object || !Keys(Source->AsObject(),{TEXT("key"),TEXT("relationship")},Error) ||
                !Source->AsObject()->TryGetStringField(TEXT("key"),Other) || !Token(Other) || Other==Key ||
                !Source->AsObject()->TryGetStringField(TEXT("relationship"),Relationship) || !Token(Relationship)) return false;
            if (!EntryKeys.Contains(Other))
            {
                FObject Existing; bool Exists=false;
                int64 RelatedTick=0;
                if (!Read(Store,NoteId(P.ThreadId,Other),Existing,Exists,Error,&RelatedTick) || !Exists ||
                    RelatedTick>Context.WorldTick || Id(Existing,TEXT("thread_id"))!=P.ThreadId ||
                    Id(Existing,TEXT("perspective_id"))!=P.PerspectiveId || Existing->GetStringField(TEXT("key"))!=Other)
                { if (Error.IsEmpty()) Error=TEXT("A continuity relationship requires an existing note in the same private thread."); return false; }
            }
            Links.Add(Source);
        }
        const FObject* ProposedCourse=nullptr;
        const TArray<TSharedPtr<FJsonValue>>* Stages=nullptr;
        if (Entry->TryGetObjectField(TEXT("course"),ProposedCourse) && ProposedCourse &&
            (*ProposedCourse)->TryGetArrayField(TEXT("stages"),Stages))
        {
            if (Stages->Num()>RemainingStages)
            { Error=TEXT("These courses exceed this decision's admitted combined working graph."); return false; }
            RemainingStages-=Stages->Num();
            if (Found)
            {
                const FObject* Projected=nullptr; const TArray<TSharedPtr<FJsonValue>>* Notes=nullptr;
                if (!(*Perspective)->TryGetObjectField(TEXT("continuity_memory"),Projected) || !Projected ||
                    !(*Projected)->TryGetArrayField(TEXT("notes"),Notes) || !Notes->ContainsByPredicate([&](const auto& N)
                    {
                        const auto Prior=N->AsObject();
                        return Prior->HasField(TEXT("course")) && Prior->GetStringField(TEXT("key"))==Key &&
                            Prior->GetStringField(TEXT("revision_id"))==Current;
                    }))
                { Error=TEXT("A course cannot be revised without its current fully projected predecessor."); return false; }
            }
        }
        if (!Course::Apply(Store,P,Entry,*Rule,AppliedNodes,SeenEvidence,ClaimedNodes,Context.WorldTick,State,Error)) return false;
        const auto Revision=Stable(Note.ToString()+TEXT(":revision:")+P.JobId.ToString()+TEXT(":")+P.ContextStamp);
        State->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-continuity-note.v1"));
        State->SetStringField(TEXT("thread_id"),P.ThreadId.ToString()); State->SetStringField(TEXT("perspective_id"),P.PerspectiveId.ToString());
        State->SetStringField(TEXT("key"),Key); State->SetStringField(TEXT("rule_id"),RuleId); State->SetStringField(TEXT("kind"),Rule->Kind.ToString());
        State->SetStringField(TEXT("interpretation"),Meaning); State->SetStringField(TEXT("subject_id"),Subject); State->SetStringField(TEXT("target_id"),Target);
        State->SetStringField(TEXT("revision_id"),Revision.ToString()); State->SetStringField(TEXT("previous_revision_id"),Current);
        State->SetStringField(TEXT("definition_fingerprint"),P.DefinitionFingerprint); State->SetStringField(TEXT("source_job_id"),P.JobId.ToString());
        State->SetStringField(TEXT("updated_tick"),LexToString(Context.WorldTick));
        if (!Found) State->SetStringField(TEXT("created_tick"),LexToString(Context.WorldTick));
        State->SetArrayField(TEXT("evidence_event_ids"),Evidence); State->SetArrayField(TEXT("links"),Links);
        State->SetBoolField(TEXT("canonical_truth"),false); State->SetBoolField(TEXT("player_disclosure"),false);
        FObject Evaluated;
        if (!Assessment(Store,*P.Definition,*Rule,NoteContext(Context,State),Evaluated,Error)) return false;
        State->SetObjectField(TEXT("assessment"),Evaluated);
        FOGWorldEvent Receipt; Receipt.EventId=Revision; Receipt.EventType=TEXT("intelligence.continuity_revised");
        Receipt.PrimaryEntity=P.PerspectiveId; Receipt.RelatedEntities={P.ThreadId,Note,P.JobId,P.SourceEventId};
        Receipt.WorldTick=Context.WorldTick; Receipt.PayloadJson=Encode(State); Receipt.bChronicleEligible=false;
        if (!Store.AppendWorldEvent(Receipt,Error) || !Store.UpsertEntity(Note,TEXT("intelligence_continuity"),Context.WorldTick,Encode(State),Error)) return false;
    }
    return true;
}

