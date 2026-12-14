#include "Intelligence/OGNarrativeAuthorshipService.h"
#include "OGNarrativeCausality.h"
#include "OGNarrativeLineReceipt.h"
#include "OGNarrativeBelief.h"
#include "World/OGStrategicRuleExecution.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
using FValues=TArray<TSharedPtr<FJsonValue>>;
FString Encode(const FObject& O)
{ FString Text; FJsonSerializer::Serialize(O.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Parse(const FString& Text,FObject& O,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),O) || !O)
    { if (Error.IsEmpty()) Error=TEXT("Narrative observation lost its retained typed evidence."); return false; }
    return true;
}
FOGEntityId Id(const FObject& O,const TCHAR* Key)
{ FString Text; FGuid Guid; return O && O->TryGetStringField(Key,Text) && FGuid::Parse(Text,Guid)?FOGEntityId(Guid):FOGEntityId(); }
FOGEntityId Stable(const FString& Text)
{ FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,Guid); return FOGEntityId(Guid); }
bool Read(IOGWorldStore& Store,const FOGEntityId& Entity,FName Kind,int64 Tick,FObject& Out,FString& Raw,FString& Error)
{
    bool Found=false; FName Actual; int64 Revision=0;
    if (!Store.TryReadEntity(Entity,Found,Actual,Raw,Revision,Error)) return false;
    if (!Found || Actual!=Kind || Tick<0)
    { Error=TEXT("An actually observed narrative source is unavailable at this tick."); return false; }
    return Parse(Raw,Out,Error);
}
bool Receipt(IOGWorldStore& Store,const FOGEntityId& Id,FName Type,int64 Tick,FOGWorldEvent& Out,FString& Error)
{
    bool Found=false;
    if (!Store.TryReadWorldEvent(Id,Found,Out,Error)) return false;
    if (!Found || Out.EventId!=Id || Out.EventType!=Type || Out.WorldTick<0 || Out.WorldTick>Tick)
    { Error=TEXT("A diegetic discovery has no matching actual canonical receipt."); return false; }
    return true;
}
bool Authored(IOGWorldStore& Store,const FOGEntityId& Entity,FName Kind,FName Type,int64 Tick,FObject& State,FOGWorldEvent& Source,FString& Error)
{
    FString Raw;
    if (!Read(Store,Entity,Kind,Tick,State,Raw,Error) || !Receipt(Store,Id(State,TEXT("receipt_id")),Type,Tick,Source,Error)) return false;
    int64 Created=0;
    if (!OGNarrativeCausality::Created(State,Created,Error) || Source.WorldTick!=Created ||
        Source.PrimaryEntity!=Id(State,Kind==TEXT("narrative_document")?TEXT("viewer_id"):TEXT("perspective_id")) ||
        !Source.RelatedEntities.Contains(Entity) || !Source.PayloadJson.Equals(Raw,ESearchCase::CaseSensitive))
    { Error=TEXT("The disclosed narrative state differs from its actual authorship receipt."); return false; }
    return true;
}
bool Advance(const FObject& Progress,const FObject& Document,FObject& Line,FString& Error)
{
    FString BeforeText,AfterText,LineKey; int32 Before=0,After=0; const FValues* Lines=nullptr;
    if (!Progress->TryGetStringField(TEXT("previous_line"),BeforeText) || !LexTryParseString(Before,*BeforeText) || Before<0 || Before==MAX_int32 || BeforeText!=LexToString(Before) ||
        !Progress->TryGetStringField(TEXT("next_line"),AfterText) || !LexTryParseString(After,*AfterText) || After!=Before+1 || AfterText!=LexToString(After) ||
        !Progress->TryGetStringField(TEXT("presented_line_id"),LineKey) || LineKey.IsEmpty() ||
        !Document->TryGetArrayField(TEXT("lines"),Lines) || !Lines->IsValidIndex(Before) || !(*Lines)[Before] || (*Lines)[Before]->Type!=EJson::Object)
    { Error=TEXT("Knowledge discovery requires one actually presented line, never a skipped interval."); return false; }
    Line=(*Lines)[Before]->AsObject(); FString Key;
    if (!Line->TryGetStringField(TEXT("key"),Key) || !Key.Equals(LineKey,ESearchCase::CaseSensitive))
    { Error=TEXT("The presented line differs from its retained narrative source."); return false; }
    return true;
}
bool IsReported(const FObject& Line,const FOGEntityId& Claim)
{
    const FValues* Reported=nullptr;
    return Line->TryGetArrayField(TEXT("reported_claim_refs"),Reported) && Reported &&
        Reported->ContainsByPredicate([&](const auto& Ref){return Ref && Ref->AsString()==Claim.ToString();});
}
FObject Meaning(const FObject& Claim,const FOGEntityId& ClaimId,bool Legacy=false)
{
    auto Value=MakeShared<FJsonObject>();
    Value->SetStringField(TEXT("schema"),Legacy?TEXT("noworld.disclosed-narrative-claim.v1"):TEXT("noworld.disclosed-narrative-claim.v2"));
    Value->SetStringField(TEXT("claim_id"),ClaimId.ToString()); Value->SetStringField(TEXT("subject_id"),Id(Claim,TEXT("subject_id")).ToString());
    Value->SetStringField(TEXT("predicate"),Claim->GetStringField(TEXT("predicate"))); Value->SetField(TEXT("value"),Claim->TryGetField(TEXT("value")));
    if (Legacy) Value->SetStringField(TEXT("epistemic_status"),Claim->GetStringField(TEXT("status")));
    return Value;
}
bool Teaches(const FObject& Document)
{
    bool PlayerOnly=false,Enabled=false;
    Document->TryGetBoolField(TEXT("player_only"),PlayerOnly); Document->TryGetBoolField(TEXT("teaches_presented_claims"),Enabled);
    return Enabled && !PlayerOnly;
}

FOGEntityId LineAddress(const FOGEntityId& Document,int32 Ordinal)
{
    return Stable(TEXT("noworld:line-observation:")+Document.ToString()+TEXT(":")+LexToString(Ordinal));
}

bool RecordLine(IOGWorldStore& Store,const FObject& Progress,const FObject& Document,
    const FOGWorldEvent& Presented,const FString& LineKey,FString& Error)
{
    const FValues* Developments=nullptr;
    if (!Document->HasField(TEXT("developments"))) return true;
    if (!Document->TryGetArrayField(TEXT("developments"),Developments) || !Developments) return false;
    bool Referenced=false;
    for (const auto& Value:*Developments)
    {
        FString Name;
        if (!Value || Value->Type!=EJson::Object || !Value->AsObject()->TryGetStringField(TEXT("line_key"),Name)) return false;
        Referenced|=Name.Equals(LineKey,ESearchCase::CaseSensitive);
    }
    if (!Referenced) return true;
    FString Format; bool Grants=true;
    if (!Progress->TryGetStringField(TEXT("schema"),Format) || Format!=TEXT("noworld.discourse-progress.v1") ||
        !Progress->TryGetBoolField(TEXT("grants_character_knowledge"),Grants) || Grants) return false;
    const auto DocumentId=Id(Progress,TEXT("document_id"));
    const int32 Ordinal=FCString::Atoi(*Progress->GetStringField(TEXT("previous_line"))); // canonicalized by Advance
    const auto Index=LineAddress(DocumentId,Ordinal);
    FOGWorldEvent Previous;
    if (!OGNarrativeLineReceipt::Find(Store,DocumentId,Presented.PrimaryEntity,Ordinal,LineKey,
        Id(Progress,TEXT("source_receipt")),Presented.WorldTick,Previous,Error)) return false;
    if (Previous.EventId.IsValid())
    {
        if (Previous.EventId==Presented.EventId) return true;
        Error=TEXT("A previously witnessed line cannot be attributed to a different presentation.");
        return false;
    }
    FName Kind; FString Raw; bool Found=false; int64 Revision=0;
    if (!Store.TryReadEntity(Index,Found,Kind,Raw,Revision,Error)) return false;
    if (Found) { Error=TEXT("A narrative line address belongs to later history."); return false; }
    auto Row=MakeShared<FJsonObject>();
    Row->SetStringField(TEXT("schema"),TEXT("noworld.narrative-line-witness.v1"));
    Row->SetStringField(TEXT("document_id"),DocumentId.ToString());
    Row->SetStringField(TEXT("viewer_id"),Presented.PrimaryEntity.ToString());
    Row->SetStringField(TEXT("ordinal"),LexToString(Ordinal));
    Row->SetStringField(TEXT("receipt_id"),Presented.EventId.ToString());
    return Store.UpsertEntity(Index,TEXT("narrative_line_witness"),Presented.WorldTick,Encode(Row),Error);
}
}

bool OGNarrativeLineReceipt::Find(IOGWorldStore& Store,const FOGEntityId& Document,const FOGEntityId& Viewer,
    int32 Ordinal,const FString& Line,const FOGEntityId& Publication,int64 Tick,FOGWorldEvent& Out,FString& Error)
{
    Out={};
    if (!Document.IsValid() || !Viewer.IsValid() || Ordinal<0 || Line.IsEmpty() || !Publication.IsValid() || Tick<0)
    { Error=TEXT("A narrative line lookup needs its exact publication and audience."); return false; }
    FName Kind; FString Raw; int64 Revision=0; bool Found=false;
    if (!Store.TryReadEntity(LineAddress(Document,Ordinal),Found,Kind,Raw,Revision,Error)) return false;
    if (!Found) return true;
    FObject Address,State,Progress,Seen;
    FOGWorldEvent Authorship,Presented;
    FString Format,Position,Name;
    bool Dismissed=true,Grants=true;
    if (Kind!=TEXT("narrative_line_witness") || !Parse(Raw,Address,Error) ||
        !Address->TryGetStringField(TEXT("schema"),Format) || Format!=TEXT("noworld.narrative-line-witness.v1") ||
        Id(Address,TEXT("document_id"))!=Document || Id(Address,TEXT("viewer_id"))!=Viewer ||
        !Address->TryGetStringField(TEXT("ordinal"),Position) || Position!=LexToString(Ordinal) ||
        !Receipt(Store,Id(Address,TEXT("receipt_id")),TEXT("narrative.presentation.advanced"),MAX_int64,Presented,Error))
    { if (Error.IsEmpty()) Error=TEXT("A presentation witness lost its immutable address."); return false; }
    if (Presented.WorldTick>Tick) return true;
    if (!Authored(Store,Document,TEXT("narrative_document"),TEXT("narrative.authored"),Tick,State,Authorship,Error) ||
        Authorship.EventId!=Publication || Authorship.PrimaryEntity!=Viewer ||
        Presented.PrimaryEntity!=Viewer || !Presented.RelatedEntities.Contains(Document) ||
        !Presented.RelatedEntities.Contains(Publication) || !OGNarrativeCausality::Precedes(Store,Authorship,Presented,Error) ||
        !Parse(Presented.PayloadJson,Progress,Error) ||
        !Progress->TryGetStringField(TEXT("schema"),Format) || Format!=TEXT("noworld.discourse-progress.v1") ||
        Id(Progress,TEXT("document_id"))!=Document || Id(Progress,TEXT("viewer_id"))!=Viewer ||
        Id(Progress,TEXT("source_receipt"))!=Publication ||
        !Progress->TryGetBoolField(TEXT("grants_character_knowledge"),Grants) || Grants ||
        !Progress->TryGetBoolField(TEXT("dismissed"),Dismissed) || Dismissed ||
        !Progress->TryGetStringField(TEXT("previous_line"),Position) || Position!=LexToString(Ordinal) ||
        !Advance(Progress,State,Seen,Error) || !Seen->TryGetStringField(TEXT("key"),Name) ||
        !Name.Equals(Line,ESearchCase::CaseSensitive))
    { if (Error.IsEmpty()) Error=TEXT("A recalled passage no longer matches an actual presented line."); return false; }
    Out=MoveTemp(Presented);
    return true;
}
bool FOGNarrativeAuthorshipService::ObservePresentation(const FOGWorldEvent& Presented,int64 Tick,FString& Error)
{
    if (Presented.EventType!=TEXT("narrative.presentation.advanced")) return true;
    if (!Store.IsWriteTransactionActive() || Presented.WorldTick!=Tick)
    { Error=TEXT("Diegetic discovery requires the actual presentation transaction and observation tick."); return false; }
    FOGWorldEvent Retained;
    if (!Receipt(Store,Presented.EventId,Presented.EventType,Tick,Retained,Error) || Retained.PrimaryEntity!=Presented.PrimaryEntity ||
        !Retained.PayloadJson.Equals(Presented.PayloadJson,ESearchCase::CaseSensitive) ||
        Retained.RelatedEntities!=Presented.RelatedEntities || Retained.WorldTick!=Tick) return false;
    FObject Progress; if (!Parse(Presented.PayloadJson,Progress,Error)) return false;
    bool Dismissed=false; FString LineKey;
    if (!Progress->TryGetBoolField(TEXT("dismissed"),Dismissed) || Dismissed ||
        !Progress->TryGetStringField(TEXT("presented_line_id"),LineKey) || LineKey.IsEmpty()) return true;
    const auto DocumentId=Id(Progress,TEXT("document_id")),Viewer=Id(Progress,TEXT("viewer_id"));
    if (!DocumentId.IsValid() || Viewer!=Presented.PrimaryEntity || !Presented.RelatedEntities.Contains(DocumentId)) return false;
    FObject Document; FOGWorldEvent DocumentReceipt;
    if (!Authored(Store,DocumentId,TEXT("narrative_document"),TEXT("narrative.authored"),Tick,Document,DocumentReceipt,Error) ||
        DocumentReceipt.PrimaryEntity!=Viewer || Id(Document,TEXT("viewer_id"))!=Viewer || DocumentReceipt.EventId!=Id(Progress,TEXT("source_receipt"))) return false;
    if (!Teaches(Document) && !Document->HasField(TEXT("developments"))) return true;
    if (!Retained.RelatedEntities.Contains(DocumentId) || !Retained.RelatedEntities.Contains(DocumentReceipt.EventId) ||
        !OGNarrativeCausality::Precedes(Store,DocumentReceipt,Retained,Error)) return false;
    FObject Line;
    if (!Advance(Progress,Document,Line,Error) || !RecordLine(Store,Progress,Document,Retained,LineKey,Error)) return false;
    if (!Teaches(Document)) return true;
    const FValues* References=nullptr;
    if (!Line->TryGetArrayField(TEXT("claim_refs"),References)) return false;
    FString Predicate; if (!Document->TryGetStringField(TEXT("presented_knowledge_json"),Predicate)) return false;
    for (const auto& Ref:*References)
    {
        FString Text; FGuid Guid;
        if (!Ref || !Ref->TryGetString(Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid()) return false;
        const FOGEntityId ClaimId(Guid); FObject Claim; FOGWorldEvent ClaimReceipt;
        if (!Authored(Store,ClaimId,TEXT("narrative_assertion"),TEXT("narrative.assertion_established"),Tick,Claim,ClaimReceipt,Error) ||
            Claim->GetStringField(TEXT("scope"))!=Document->GetStringField(TEXT("scope")) ||
            !OGNarrativeCausality::Precedes(Store,ClaimReceipt,DocumentReceipt,Error)) return false;
        FOGStrategicRuleContext Observation; Observation.ActorId=Observation.TargetId=Viewer; Observation.SubjectId=Id(Claim,TEXT("subject_id"));
        Observation.LocationId=Id(Document,TEXT("location_id")); Observation.WorldTick=Tick; Observation.PackageHost=Host;
        Observation.Bindings.Add(TEXT("actor"),Viewer); Observation.Bindings.Add(TEXT("target"),Viewer);
        Observation.Bindings.Add(TEXT("subject"),Observation.SubjectId); Observation.Bindings.Add(TEXT("cause"),Presented.EventId);
        Observation.Facts=MakeShared<FJsonObject>(); Observation.Facts->SetObjectField(TEXT("narrative_candidate"),Document);
        Observation.Facts->SetObjectField(TEXT("presented_line"),Line); Observation.Facts->SetObjectField(TEXT("presented_claim"),Claim);
        Observation.Evidence=MakeShared<FJsonObject>(); bool Allowed=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Predicate,Observation,Allowed,Error)) return false;
        if (!Allowed) continue;
        const auto LearnedId=Stable(Presented.EventId.ToString()+TEXT(":disclosed:")+ClaimId.ToString());
        bool Found=false; FOGWorldEvent OldReceipt;
        if (!Store.TryReadWorldEvent(LearnedId,Found,OldReceipt,Error)) return false;
        if (Found)
        {
            if (OldReceipt.EventId!=LearnedId || OldReceipt.EventType!=TEXT("narrative.claim_disclosed") ||
                OldReceipt.PrimaryEntity!=Viewer || OldReceipt.WorldTick!=Tick || !OldReceipt.RelatedEntities.Contains(ClaimId) ||
                !OldReceipt.RelatedEntities.Contains(DocumentId) || !OldReceipt.RelatedEntities.Contains(DocumentReceipt.EventId) ||
                !OldReceipt.RelatedEntities.Contains(ClaimReceipt.EventId) || !OldReceipt.RelatedEntities.Contains(Retained.EventId) ||
                !OGNarrativeCausality::Precedes(Store,Retained,OldReceipt,Error)) return false;
            continue; // An observation replay cannot overwrite a later belief.
        }
        // A speaker's indirect evidence remains testimony. It can coexist
        // with a first-hand observation and cannot demote or confirm it.
        const bool Reported=IsReported(Line,ClaimId);
        const FName Key=Reported?FName(TEXT("narrative.testimony")):FName(TEXT("narrative.assertion"));
        FOGKnowledgeFactRecord Fact,Previous; bool HasPrevious=false;
        if (!Store.TryReadKnowledgeFact(Viewer,Key,ClaimId,HasPrevious,Previous,Error)) return false;
        if (HasPrevious && Previous.UpdatedWorldTick>Tick) return false;
        const FString Status=Claim->GetStringField(TEXT("status"));
        const bool Confirmed=!Reported && (Status==TEXT("foundation") || Status==TEXT("constructed"));
        Fact.OwnerEntityId=Viewer; Fact.SubjectEntityId=ClaimId; Fact.FactKey=Key;
        Fact.ValueJson=Encode(Meaning(Claim,ClaimId)); Fact.BeliefState=Confirmed?FName(TEXT("confirmed")):FName(TEXT("rumor"));
        Fact.ConfidenceBps=Confirmed?10000:0; Fact.SourceEventId=LearnedId; Fact.SourceEntityId=DocumentId;
        Fact.LearnedWorldTick=HasPrevious?Previous.LearnedWorldTick:Tick; Fact.UpdatedWorldTick=Tick;
        Fact.bHasEvidenceWorldTick=true; Fact.EvidenceWorldTick=Tick;
        auto Body=MakeShared<FJsonObject>(); Body->SetStringField(TEXT("schema"),TEXT("noworld.narrative-knowledge-receipt.v2"));
        Body->SetStringField(TEXT("knowledge_key"),Key.ToString());
        Body->SetStringField(TEXT("viewer_id"),Viewer.ToString()); Body->SetStringField(TEXT("claim_id"),ClaimId.ToString());
        Body->SetStringField(TEXT("document_id"),DocumentId.ToString()); Body->SetStringField(TEXT("line_id"),LineKey);
        Body->SetStringField(TEXT("presentation_receipt_id"),Presented.EventId.ToString());
        Body->SetStringField(TEXT("authorship_receipt_id"),DocumentReceipt.EventId.ToString()); Body->SetStringField(TEXT("claim_receipt_id"),ClaimReceipt.EventId.ToString());
        Body->SetStringField(TEXT("value_json"),Fact.ValueJson); Body->SetStringField(TEXT("belief_state"),Fact.BeliefState.ToString()); Body->SetNumberField(TEXT("confidence_bps"),Fact.ConfidenceBps);
        Body->SetStringField(TEXT("learned_tick"),LexToString(Fact.LearnedWorldTick)); Body->SetStringField(TEXT("updated_tick"),LexToString(Tick));
        Body->SetStringField(TEXT("definition_id"),Document->GetStringField(TEXT("definition_id")));
        Body->SetStringField(TEXT("definition_fingerprint"),Document->GetStringField(TEXT("definition_fingerprint")));
        Body->SetStringField(TEXT("source_revision"),Document->GetStringField(TEXT("source_revision"))); Body->SetObjectField(TEXT("observation_evidence"),Observation.Evidence);
        FOGWorldEvent Learned; Learned.EventId=LearnedId; Learned.EventType=TEXT("narrative.claim_disclosed"); Learned.PrimaryEntity=Viewer;
        Learned.RelatedEntities={DocumentId,ClaimId,Presented.EventId,DocumentReceipt.EventId,ClaimReceipt.EventId};
        Learned.WorldTick=Tick; Learned.bChronicleEligible=false; Learned.PayloadJson=Encode(Body);
        if (!Store.UpsertKnowledgeFact(Fact,Error) || !Store.AppendWorldEvent(Learned,Error)) return false;
    }
    return true;
}

bool FOGNarrativeAuthorshipService::VerifyKnowledgeFact(IOGWorldStore& Store,const FOGKnowledgeFactRecord& Fact,int64 Tick,bool& Visible,FString& Error)
{
    Visible=false;
    if (!OGNarrativeBelief::Presented(Fact.FactKey) || !Fact.OwnerEntityId.IsValid() || !Fact.SubjectEntityId.IsValid() ||
        Fact.LearnedWorldTick<0 || Fact.UpdatedWorldTick<Fact.LearnedWorldTick || Fact.UpdatedWorldTick>Tick ||
        !Fact.bHasEvidenceWorldTick || Fact.EvidenceWorldTick!=Fact.UpdatedWorldTick || !Fact.LanguageContextId.IsEmpty()) return true;
    bool Found=false; FOGWorldEvent Learned;
    if (!Store.TryReadWorldEvent(Fact.SourceEventId,Found,Learned,Error)) return false;
    if (!Found || Learned.EventId!=Fact.SourceEventId || Learned.EventType!=TEXT("narrative.claim_disclosed") || Learned.PrimaryEntity!=Fact.OwnerEntityId ||
        Learned.WorldTick!=Fact.UpdatedWorldTick || !Learned.RelatedEntities.Contains(Fact.SubjectEntityId) || !Learned.RelatedEntities.Contains(Fact.SourceEntityId)) return true;
    FObject Body; if (!Parse(Learned.PayloadJson,Body,Error)) return false;
    FString Schema,KnowledgeKey;
    if (!Body->TryGetStringField(TEXT("schema"),Schema)) return true;
    const bool Legacy=Schema==TEXT("noworld.narrative-knowledge-receipt.v1");
    if (Legacy?Fact.FactKey!=TEXT("narrative.assertion"):
        (Schema!=TEXT("noworld.narrative-knowledge-receipt.v2") ||
         !Body->TryGetStringField(TEXT("knowledge_key"),KnowledgeKey) || KnowledgeKey!=Fact.FactKey.ToString())) return true;
    FString Value,Belief,FirstTick,LastTick; double Confidence=0;
    if (Id(Body,TEXT("viewer_id"))!=Fact.OwnerEntityId || Id(Body,TEXT("claim_id"))!=Fact.SubjectEntityId || Id(Body,TEXT("document_id"))!=Fact.SourceEntityId ||
        !Body->TryGetStringField(TEXT("value_json"),Value) || Value!=Fact.ValueJson || !Body->TryGetStringField(TEXT("belief_state"),Belief) || FName(*Belief)!=Fact.BeliefState ||
        !Body->TryGetNumberField(TEXT("confidence_bps"),Confidence) || Confidence!=Fact.ConfidenceBps ||
        !Body->TryGetStringField(TEXT("learned_tick"),FirstTick) || FirstTick!=LexToString(Fact.LearnedWorldTick) ||
        !Body->TryGetStringField(TEXT("updated_tick"),LastTick) || LastTick!=LexToString(Fact.UpdatedWorldTick)) return true;
    FObject Document,Claim,Progress,Line; FOGWorldEvent Authorship,Truth,Presented;
    if (!Authored(Store,Fact.SourceEntityId,TEXT("narrative_document"),TEXT("narrative.authored"),Tick,Document,Authorship,Error) ||
        !Authored(Store,Fact.SubjectEntityId,TEXT("narrative_assertion"),TEXT("narrative.assertion_established"),Tick,Claim,Truth,Error) ||
        !Receipt(Store,Id(Body,TEXT("presentation_receipt_id")),TEXT("narrative.presentation.advanced"),Tick,Presented,Error)) return false;
    if (!Teaches(Document) ||
        Learned.EventId!=Stable(Presented.EventId.ToString()+TEXT(":disclosed:")+Fact.SubjectEntityId.ToString()) ||
        !Learned.RelatedEntities.Contains(Presented.EventId) || !Learned.RelatedEntities.Contains(Authorship.EventId) ||
        !Learned.RelatedEntities.Contains(Truth.EventId) || Authorship.PrimaryEntity!=Fact.OwnerEntityId ||
        Id(Document,TEXT("viewer_id"))!=Fact.OwnerEntityId ||
        Authorship.EventId!=Id(Body,TEXT("authorship_receipt_id")) || Truth.EventId!=Id(Body,TEXT("claim_receipt_id")) ||
        Presented.PrimaryEntity!=Fact.OwnerEntityId || Presented.WorldTick!=Fact.UpdatedWorldTick ||
        !Presented.RelatedEntities.Contains(Fact.SourceEntityId) || !Presented.RelatedEntities.Contains(Authorship.EventId) ||
        Claim->GetStringField(TEXT("scope"))!=Document->GetStringField(TEXT("scope")) ||
        Body->GetStringField(TEXT("definition_id"))!=Document->GetStringField(TEXT("definition_id")) ||
        Body->GetStringField(TEXT("definition_fingerprint"))!=Document->GetStringField(TEXT("definition_fingerprint")) ||
        Body->GetStringField(TEXT("source_revision"))!=Document->GetStringField(TEXT("source_revision"))) return true;
    if (!OGNarrativeCausality::Precedes(Store,Truth,Authorship,Error) ||
        !OGNarrativeCausality::Precedes(Store,Authorship,Presented,Error) ||
        !OGNarrativeCausality::Precedes(Store,Presented,Learned,Error) ||
        !Parse(Presented.PayloadJson,Progress,Error)) return false;
    bool Dismissed=true;
    if (!Progress->TryGetBoolField(TEXT("dismissed"),Dismissed) || Dismissed || Id(Progress,TEXT("document_id"))!=Fact.SourceEntityId ||
        Id(Progress,TEXT("viewer_id"))!=Fact.OwnerEntityId || Id(Progress,TEXT("source_receipt"))!=Authorship.EventId || !Advance(Progress,Document,Line,Error)) return true;
    const FValues* Refs=nullptr; bool Referenced=false;
    if (!Line->TryGetArrayField(TEXT("claim_refs"),Refs)) return false;
    for (const auto& Ref:*Refs) if (Ref->AsString()==Fact.SubjectEntityId.ToString()) Referenced=true;
    const bool Reported=IsReported(Line,Fact.SubjectEntityId);
    if (Reported!=(Fact.FactKey==TEXT("narrative.testimony")) || (Reported && !Id(Line,TEXT("speaker_id")).IsValid())) return true;
    const FString Status=Claim->GetStringField(TEXT("status"));
    const bool Confirmed=!Reported && (Status==TEXT("foundation") || Status==TEXT("constructed"));
    Visible=Referenced && Line->GetStringField(TEXT("key"))==Body->GetStringField(TEXT("line_id")) &&
        Encode(Meaning(Claim,Fact.SubjectEntityId,Legacy)).Equals(Fact.ValueJson,ESearchCase::CaseSensitive) &&
        Fact.BeliefState==(Confirmed?FName(TEXT("confirmed")):FName(TEXT("rumor"))) && Fact.ConfidenceBps==(Confirmed?10000:0);
    return true;
}
