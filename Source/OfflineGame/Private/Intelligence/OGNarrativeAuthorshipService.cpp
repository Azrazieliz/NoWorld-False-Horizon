#include "Intelligence/OGNarrativeAuthorshipService.h"
#include "OGGroundedKnowledge.h"
#include "OGNarrativeCausality.h"
#include "OGNarrativeLineReceipt.h"
#include "OGNarrativePlayerControl.h"
#include "OGNarrativeSourceTranscript.h"
#include "OGNarrativeBelief.h"
#include "World/OGSharedWorldStateService.h"
#include "Intelligence/OGIntelligenceService.h"
#include "Intelligence/OGIntelligenceContentAdmissionService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGWorldIndividualDefinitions.h"
#include "Narrative/OGNarrativeService.h"
#include "Narrative/OGNarrativeChronicle.h"
#include "Runtime/OGNarrativePresentation.h"
#include "Dom/JsonObject.h"
#include "JsonObjectConverter.h"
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
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),O) || !O)
    { if (Error.IsEmpty()) Error=TEXT("Narrative authority lost its typed retained value."); return false; }
    return true;
}
FOGEntityId Stable(const FString& Text)
{ FGuid G; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,G); return FOGEntityId(G); }
FOGEntityId Id(const FObject& O,const TCHAR* Key)
{ FString Text; FGuid G; return O && O->TryGetStringField(Key,Text) && FGuid::Parse(Text,G)?FOGEntityId(G):FOGEntityId(); }
bool Token(const FString& Text)
{
    if (Text.IsEmpty() || Text.Len()>256) return false;
    for (TCHAR C:Text) if (!FChar::IsAlnum(C) && C!='_' && C!='-' && C!='.' && C!=':') return false;
    return true;
}
bool Keys(const FObject& O,const TSet<FString>& Allowed,FString& Error)
{
    if (!O) return false;
    for (const auto& Pair:O->Values) if (!Allowed.Contains(Pair.Key))
    { Error=TEXT("An original narrative record contains an unsupported field."); return false; }
    return true;
}
FObject Copy(const FObject& O)
{ auto R=MakeShared<FJsonObject>(); if (O) R->Values=O->Values; return R; }
bool Equal(const TSharedPtr<FJsonValue>& A,const TSharedPtr<FJsonValue>& B)
{
    if (!A || !B || A->Type!=B->Type) return false;
    if (A->Type==EJson::Object)
    {
        const auto Left=A->AsObject(),Right=B->AsObject();
        if (Left->Values.Num()!=Right->Values.Num()) return false;
        for (const auto& Pair:Left->Values)
        { const auto* Value=Right->Values.Find(Pair.Key); if (!Value || !Equal(Pair.Value,*Value)) return false; }
        return true;
    }
    if (A->Type==EJson::Array)
    {
        const auto& Left=A->AsArray(); const auto& Right=B->AsArray();
        if (Left.Num()!=Right.Num()) return false;
        for (int32 I=0;I<Left.Num();++I) if (!Equal(Left[I],Right[I])) return false;
        return true;
    }
    if (A->Type==EJson::String) return A->AsString()==B->AsString();
    if (A->Type==EJson::Number) return A->AsNumber()==B->AsNumber();
    if (A->Type==EJson::Boolean) return A->AsBool()==B->AsBool();
    return A->Type==EJson::Null;
}
bool Read(IOGWorldStore& Store,const FOGEntityId& Entity,FName Wanted,FObject& Out,
    bool& Found,FString& Error,int64* Updated=nullptr)
{
    FName Kind; FString Text; int64 Revision=0;
    if (!Store.TryReadEntity(Entity,Found,Kind,Text,Revision,Error)) return false;
    if (Updated) *Updated=-1;
    if (!Found) { Out=MakeShared<FJsonObject>(); return true; }
    if (Kind!=Wanted) { Error=TEXT("An original narrative identity conflicts with another canonical entity."); return false; }
    return Parse(Text,Out,Error) && (!Updated || OGNarrativeCausality::Created(Out,*Updated,Error));
}
bool Immutable(IOGWorldStore& Store,const FOGEntityId& Entity,FName Kind,int64 Tick,
    const FObject& State,FString& Error)
{
    bool Found=false; FObject Old;
    if (!Read(Store,Entity,Kind,Old,Found,Error)) return false;
    if (Found)
    {
        if (!Equal(MakeShared<FJsonValueObject>(Old),MakeShared<FJsonValueObject>(State)))
        { Error=TEXT("Established narrative history cannot be rewritten by a later creative result."); return false; }
        return true;
    }
    return Store.UpsertEntity(Entity,Kind,Tick,Encode(State),Error);
}
FOGEntityId TruthId(FName Scope,const FOGEntityId& Subject,FName Predicate)
{ return Stable(TEXT("noworld:narrative:truth:")+Scope.ToString()+TEXT(":")+Subject.ToString()+TEXT(":")+Predicate.ToString()); }
FOGEntityId ClaimId(const FOGIntelligencePreparedJob& P,const FString& Key)
{ return Stable(TEXT("noworld:narrative:claim:")+P.ThreadId.ToString()+TEXT(":")+Key); }
FOGEntityId DocumentId(const FOGIntelligencePreparedJob& P,const FString& Key)
{ return Stable(TEXT("noworld:narrative:document:")+P.ThreadId.ToString()+TEXT(":")+Key); }
const FOGIntelligenceAuthorshipRule* Rule(const UOGIntelligenceDefinition& D,const FObject& Item)
{ FString Name; Item->TryGetStringField(TEXT("rule_id"),Name); return D.AuthorshipRules.FindByPredicate([&](const auto& R){return R.RuleId==FName(*Name);}); }
bool Array(const FObject& O,const TCHAR* Key,FValues& Out,FString& Error,bool Required=false)
{
    const FValues* Values=nullptr; Out.Reset();
    if (!O->HasField(Key)) { if (!Required) return true; Error=TEXT("An original narrative collection is absent."); return false; }
    if (!O->TryGetArrayField(Key,Values)) { Error=TEXT("An original narrative collection must be an array."); return false; }
    Out=*Values; return true;
}
bool Event(IOGWorldStore& Store,const FOGEntityId& Receipt,int64 Tick,FOGWorldEvent& Out,FString& Error)
{
    bool Found=false;
    if (!Receipt.IsValid() || !Store.TryReadWorldEvent(Receipt,Found,Out,Error) || !Found ||
        Out.EventId!=Receipt || Out.WorldTick<0 || Out.WorldTick>Tick)
    { if (Error.IsEmpty()) Error=TEXT("An original narrative assertion needs its actual retained causal evidence."); return false; }
    return true;
}
// Admit only the exact receipt and underlying causal witnesses of an immutable
// record that was already present in the bounded author projection. The
// derived composition annotations and proposed routes are never evidence.
bool RetainedAuthorshipEvidence(IOGWorldStore& Store,const FObject& Memory,FName Scope,
    int64 Tick,TSet<FString>& Evidence,FString& Error)
{
    struct FCollection { const TCHAR* Field; FName Kind; FName Type; const TCHAR* Principal; };
    const FCollection Collections[]={
        {TEXT("claims"),TEXT("narrative_assertion"),TEXT("narrative.assertion_established"),TEXT("perspective_id")},
        {TEXT("documents"),TEXT("narrative_document"),TEXT("narrative.authored"),TEXT("viewer_id")},
        {TEXT("mysteries"),TEXT("narrative_mystery"),TEXT("narrative.mystery_constructed"),TEXT("perspective_id")}};
    for (const auto& Collection:Collections)
    {
        FValues Rows;
        if (!Array(Memory,Collection.Field,Rows,Error,true)) return false;
        for (const auto& Value:Rows)
        {
            if (!Value || Value->Type!=EJson::Object) return false;
            const auto Projected=Value->AsObject();
            const auto Entity=Id(Projected,TEXT("id"));
            FObject State; bool Found=false; int64 Updated=0;
            if (!Entity.IsValid() || !Read(Store,Entity,Collection.Kind,State,Found,Error,&Updated) || !Found || Updated>Tick ||
                State->GetStringField(TEXT("scope"))!=Scope.ToString() ||
                Id(State,TEXT("receipt_id"))!=Id(Projected,TEXT("receipt_id")) ||
                !Equal(State->TryGetField(TEXT("evidence_event_ids")),Projected->TryGetField(TEXT("evidence_event_ids"))))
            { if (Error.IsEmpty()) Error=TEXT("A projected narrative witness no longer has its original source."); return false; }
            const auto Receipt=Id(State,TEXT("receipt_id"));
            FOGWorldEvent Actual; FObject Body;
            if (!Event(Store,Receipt,Tick,Actual,Error) || Actual.EventType!=Collection.Type ||
                Actual.WorldTick!=Updated || Actual.PrimaryEntity!=Id(State,Collection.Principal) ||
                !Actual.RelatedEntities.Contains(Entity) || !Parse(Actual.PayloadJson,Body,Error) ||
                !Equal(MakeShared<FJsonValueObject>(Body),MakeShared<FJsonValueObject>(State)))
            { if (Error.IsEmpty()) Error=TEXT("An earlier narrative record lost its canonical authorship receipt."); return false; }
            Evidence.Add(Receipt.ToString());
            FValues Causal;
            if (!Array(State,TEXT("evidence_event_ids"),Causal,Error,true)) return false;
            for (const auto& Ref:Causal)
            {
                FString Text; FGuid Guid; FOGWorldEvent Witness;
                if (!Ref || !Ref->TryGetString(Text) || !FGuid::Parse(Text,Guid) ||
                    !Event(Store,FOGEntityId(Guid),Updated,Witness,Error) ||
                    !OGNarrativeCausality::Precedes(Store,Witness,Actual,Error)) return false;
                Evidence.Add(Text);
            }
        }
    }
    return true;
}
FOGStrategicRuleContext CandidateContext(const FOGStrategicRuleContext& Base,const FObject& Item,
    const FOGEntityId& Subject,const FOGEntityId& Audience)
{
    auto C=Base; C.SubjectId=Subject; C.TargetId=Audience;
    C.Bindings.Add(TEXT("subject"),Subject); C.Bindings.Add(TEXT("target"),Audience);
    C.Facts=Copy(Base.Facts); C.Facts->SetObjectField(TEXT("narrative_candidate"),Item);
    C.Evidence=MakeShared<FJsonObject>(); return C;
}
bool AdmitRule(IOGWorldStore& Store,const FOGIntelligenceAuthorshipRule& R,
    const FOGStrategicRuleContext& C,bool Disclosure,FString& Error)
{
    bool Allowed=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Disclosure?R.DisclosureJson:R.AdmissionJson,C,Allowed,Error)) return false;
    if (!Allowed) { Error=TEXT("The creative development no longer meets its actual source-owned circumstances."); return false; }
    return true;
}
#include "OGNarrativeSpeakerEvidence.inl"
// A route is an opportunity to compose discourse. Even the verified co-presence
// of a witness does not mean a conversation took place or a claim was learned.
bool WitnessRoute(IOGWorldStore& Store,const FOGEntityId& Claim,const FOGEntityId& Witness,
    const FOGEntityId& Viewer,int64 Tick,FObject& Out,FString& Error)
{
    Out.Reset();
    if (Witness==Viewer || !Witness.IsValid() || !Claim.IsValid() || !Viewer.IsValid()) return true;
    bool Found=false,Visible=false; FObject Statement; int64 Created=0;
    if (!Read(Store,Claim,TEXT("narrative_assertion"),Statement,Found,Error,&Created)) return false;
    if (!Found || Created>Tick) return true;
    FOGKnowledgeFactRecord Fact; bool Direct=false;
    for (const FName Key:{FName(TEXT("narrative.assertion")),FName(TEXT("narrative.testimony")),FName(TEXT("narrative.report"))})
    {
        if (!ReadSpeakerClaim(Store,Witness,Key,Claim,Claim,Statement,Tick,Fact,Visible,Direct,Error)) return false;
        if (Visible) break;
    }
    if (!Visible) return true;
    FOGWorldIndividualView SpeakerLife,ViewerLife;
    if (!RoutePerson(Store,Witness,Tick,SpeakerLife,Error) || !RoutePerson(Store,Viewer,Tick,ViewerLife,Error)) return false;
    if (!SpeakerLife.bAvailable || !ViewerLife.bAvailable) return true;
    FOGKnowledgeFactRecord Prior;
    if (!Store.TryReadKnowledgeFact(Viewer,TEXT("narrative.assertion"),Claim,Found,Prior,Error)) return false;
    if (Found)
    {
        if (!FOGNarrativeAuthorshipService::VerifyKnowledgeFact(Store,Prior,Tick,Visible,Error)) return false;
        if (Visible) return true;
    }
    FOGWorldPresenceRecord A,B;
    if (!Store.TryReadWorldPresence(Witness,Found,A,Error)) return false;
    if (!Found || A.EntityId!=Witness || A.UpdatedWorldTick>Tick || !A.LocationId.IsValid()) return true;
    if (!Store.TryReadWorldPresence(Viewer,Found,B,Error)) return false;
    if (!Found || B.EntityId!=Viewer || B.UpdatedWorldTick>Tick || A.LocationId!=B.LocationId) return true;
    Out=MakeShared<FJsonObject>();
    Out->SetStringField(TEXT("viewer_id"),Viewer.ToString());
    Out->SetStringField(TEXT("witness_life_id"),SpeakerLife.LifeId.ToString());
    Out->SetStringField(TEXT("viewer_life_id"),ViewerLife.LifeId.ToString());
    Out->SetStringField(TEXT("evidence_mode"),Direct?TEXT("disclosed"):TEXT("testimony"));
    Out->SetStringField(TEXT("location_id"),A.LocationId.ToString());
    Out->SetStringField(TEXT("witness_presence_tick"),LexToString(A.UpdatedWorldTick));
    Out->SetStringField(TEXT("viewer_presence_tick"),LexToString(B.UpdatedWorldTick));
    auto Proof=MakeShared<FJsonObject>();
    Proof->SetStringField(TEXT("claim_ref"),Claim.ToString());
    Proof->SetStringField(TEXT("fact_key"),Fact.FactKey.ToString());
    Proof->SetStringField(TEXT("subject_id"),Claim.ToString());
    Proof->SetStringField(TEXT("source_event_id"),Fact.SourceEventId.ToString());
    Out->SetObjectField(TEXT("knowledge_witness"),Proof);
    return true;
}

#include "OGNarrativeDiscoveryRoutes.inl"
#include "OGNarrativeHistory.inl"

bool ProjectAlternatives(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,
    const FOGStrategicRuleContext& C,const FOGEntityId& Viewer,const FValues& Claims,
    FValues& Mysteries,int32& Count,int64& Bytes,bool& Complete,FString& Error)
{
    if (D.Perspective!=EOGIntelligencePerspective::WorldAuthor || Mysteries.IsEmpty()) return true;
    const FObject* Snapshot=nullptr; const FValues* Participants=nullptr;
    if (!C.Facts || !C.Facts->TryGetObjectField(TEXT("perspective"),Snapshot) ||
        !(*Snapshot)->TryGetArrayField(TEXT("participants"),Participants)) return false;
    TSet<FOGEntityId> KnownClaims,Open,Considered;
    for (const auto& Row:Claims) KnownClaims.Add(Id(Row->AsObject(),TEXT("id")));
    TMap<FOGEntityId,TSet<FOGEntityId>> Previous;
    for (const auto& Value:Mysteries)
    {
        const auto M=Value->AsObject(); const auto Claim=Id(M,TEXT("claim_ref"));
        for (const auto& Path:M->GetArrayField(TEXT("paths")))
        {
            const auto P=Path->AsObject();
            Previous.FindOrAdd(Claim).Add(Id(P,TEXT("subject_id")));
            if (P->GetBoolField(TEXT("currently_available"))) Open.Add(Claim);
        }
    }
    for (const auto& Value:Mysteries)
    {
        const auto M=Value->AsObject(); const auto Claim=Id(M,TEXT("claim_ref"));
        if (!KnownClaims.Contains(Claim) || Open.Contains(Claim) || Considered.Contains(Claim)) continue;
        const auto* R=Rule(D,M);
        if (!R || !R->bAllowMysteries || M->GetStringField(TEXT("definition_id"))!=D.DefinitionId.ToString() ||
            M->GetStringField(TEXT("source_revision"))!=D.AsterionSource.Revision) continue;
        Considered.Add(Claim);
        FValues Paths=M->GetArrayField(TEXT("paths"));
        for (const auto& Row:*Participants)
        {
            if (Count>=D.MaximumAuthorshipRecords || Bytes>=D.MaximumAuthorshipBytes) { Complete=false; break; }
            const auto Actor=Row->AsObject(); const auto Witness=Id(Actor,TEXT("id"));
            if (Previous.FindOrAdd(Claim).Contains(Witness) ||
                (!R->SubjectKinds.IsEmpty() && !R->SubjectKinds.Contains(FName(*Actor->GetStringField(TEXT("kind")))))) continue;
            FObject Proof;
            if (!WitnessRoute(Store,Claim,Witness,Viewer,C.WorldTick,Proof,Error)) return false;
            if (!Proof) continue;
            const auto Cause=Id(C.Facts,TEXT("source_event_id"));
            if (!Cause.IsValid()) continue;
            auto Path=MakeShared<FJsonObject>();
            Path->SetStringField(TEXT("key"),TEXT("witness:")+Stable(M->GetStringField(TEXT("id"))+TEXT(":")+
                Witness.ToString()+TEXT(":")+Viewer.ToString()+TEXT(":")+Cause.ToString()).ToString());
            Path->SetStringField(TEXT("subject_id"),Witness.ToString());
            Path->SetStringField(TEXT("rule_id"),R->RuleId.ToString());
            Path->SetArrayField(TEXT("evidence_event_ids"),FValues{MakeShared<FJsonValueString>(Cause.ToString())});
            auto PC=CandidateContext(C,Path,Witness,Viewer); bool Approved=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,R->AdmissionJson,PC,Approved,Error)) return false;
            if (!Approved) continue;
            Path->SetObjectField(TEXT("witness_route"),Proof);
            Path->SetBoolField(TEXT("candidate_only"),true);
            Path->SetBoolField(TEXT("currently_available"),true);
            const int64 Size=FTCHARToUTF8(*Encode(Path)).Length();
            if (Size>D.MaximumAuthorshipBytes-Bytes) { Complete=false; continue; }
            ++Count; Bytes+=Size; Paths.Add(MakeShared<FJsonValueObject>(Path));
        }
        M->SetArrayField(TEXT("paths"),Paths);
    }
    return ProjectEvidencePaths(Store,D,C,Viewer,*Participants,Claims,Mysteries,Count,Bytes,Complete,Error);
}
// Plan over the already scoped projection only. Directed premise arcs retain
// their original meaning. Shared receipts/participants are associations, never
// an inference of causation. The result is recomputed at context revalidation.
bool Composition(IOGWorldStore& Store,const FOGEntityId& Viewer,int64 Tick,const FValues& Claims,
    const FValues& Documents,const FValues& Mysteries,int64 Limit,int64& Bytes,bool& Complete,FString& Error)
{
    TSet<FString> ById;
    TMap<FString,TArray<FString>> DocumentsFor,QuestionsFor;
    TMap<FString,FObject> LastStatement;
    TMap<FString,TArray<FObject>> StatementsBySubject;
    TMap<FString,FString> FirstEvidence;
    TMap<FString,FString> RecordForReceipt;
    TMap<FString,TArray<FString>> Dependents;
    TSet<FString> Live,Potential;
    for (const auto& Value:Mysteries)
    {
        const auto M=Value->AsObject(); const auto Claim=M->GetStringField(TEXT("claim_ref"));
        QuestionsFor.FindOrAdd(Claim).Add(M->GetStringField(TEXT("id")));
        for (const auto& Path:M->GetArrayField(TEXT("paths")))
        {
            if (!Path->AsObject()->GetBoolField(TEXT("currently_available"))) continue;
            bool Candidate=false; Path->AsObject()->TryGetBoolField(TEXT("candidate_only"),Candidate);
            if (Candidate) Potential.Add(Claim); else Live.Add(Claim);
        }
    }
    for (const auto& Value:Documents)
    {
        const auto Doc=Value->AsObject();
        for (const auto& Line:Doc->GetArrayField(TEXT("lines")))
            for (const auto& Ref:Line->AsObject()->GetArrayField(TEXT("claim_refs")))
                DocumentsFor.FindOrAdd(Ref->AsString()).AddUnique(Doc->GetStringField(TEXT("id")));
    }
    // Annotate the same rows consumed by native authorship and its independent
    // critic. Never retain speculative edges as canonical truth.
    auto Attach=[&](const FObject& Row,const FObject& Plan)
    {
        const int64 Size=FTCHARToUTF8(*Encode(Plan)).Length()+32;
        if (Size>Limit-Bytes) { Complete=false; return; }
        Row->SetObjectField(TEXT("composition"),Plan); Bytes+=Size;
    };
    auto Refs=[](const TArray<FString>& Values)
    {
        FValues Result;
        for (const auto& Ref:Values) Result.Add(MakeShared<FJsonValueString>(Ref));
        return Result;
    };
    TArray<FObject> Chronology;
    for (const auto& Value:Claims)
    {
        const auto Row=Value->AsObject();
        const auto Key=Row->GetStringField(TEXT("id"));
        ById.Add(Key);
        RecordForReceipt.Add(Row->GetStringField(TEXT("receipt_id")),Key);
        for (const auto& Premise:Row->GetArrayField(TEXT("premises")))
            Dependents.FindOrAdd(Premise->AsString()).AddUnique(Key);
        Chronology.Add(Row);
    }
    for (const auto& Value:Documents)
    {
        const auto Doc=Value->AsObject();
        RecordForReceipt.Add(Doc->GetStringField(TEXT("receipt_id")),Doc->GetStringField(TEXT("id")));
    }
    for (const auto& Value:Mysteries)
    {
        const auto Mystery=Value->AsObject();
        RecordForReceipt.Add(Mystery->GetStringField(TEXT("receipt_id")),Mystery->GetStringField(TEXT("id")));
    }
    auto CitedRecords=[&](const FObject& Row)
    {
        TArray<FString> References;
        for (const auto& Ref:Row->GetArrayField(TEXT("evidence_event_ids")))
            if (const auto* Earlier=RecordForReceipt.Find(Ref->AsString()))
                if (*Earlier!=Row->GetStringField(TEXT("id"))) References.AddUnique(*Earlier);
        return References;
    };
    if (!OGNarrativeHistory::Chronological(Store,Chronology,Error)) return false;
    for (const auto& Row:Chronology)
    {
        const auto Key=Row->GetStringField(TEXT("id"));
        const auto Subject=Row->GetStringField(TEXT("subject_id"))+TEXT(":")+Row->GetStringField(TEXT("predicate"));
        const auto Author=Row->GetStringField(TEXT("perspective_id"));
        const auto Topic=Subject+TEXT(":")+Author;
        auto Plan=MakeShared<FJsonObject>();
        if (const auto* Earlier=LastStatement.Find(Topic))
        {
            Plan->SetStringField(TEXT("related_claim"),(*Earlier)->GetStringField(TEXT("id")));
            const bool SameValue=Equal((*Earlier)->TryGetField(TEXT("value")),Row->TryGetField(TEXT("value")));
            const bool SameEvidence=Equal((*Earlier)->TryGetField(TEXT("evidence_event_ids")),Row->TryGetField(TEXT("evidence_event_ids")));
            Plan->SetStringField(TEXT("comparison"),SameValue?(SameEvidence?TEXT("repetition"):TEXT("corroborating_value")):
                (SameEvidence?TEXT("competing_interpretation"):TEXT("different_value_and_evidence")));
            Plan->SetBoolField(TEXT("same_tick"),(*Earlier)->GetStringField(TEXT("created_tick"))==Row->GetStringField(TEXT("created_tick")));
        }
        LastStatement.Add(Topic,Row);
        // Keep the latest statement of each distinct perspective. Compare
        // literal values and shared receipts only, never infer which mind is
        // right or imply that a private interpretation has been disclosed.
        auto& Statements=StatementsBySubject.FindOrAdd(Subject);
        FValues Perspectives;
        for (const auto& Previous:Statements)
        {
            if (Previous->GetStringField(TEXT("perspective_id"))==Author) continue;
            auto Contrast=MakeShared<FJsonObject>();
            Contrast->SetStringField(TEXT("claim_id"),Previous->GetStringField(TEXT("id")));
            Contrast->SetStringField(TEXT("perspective_id"),Previous->GetStringField(TEXT("perspective_id")));
            Contrast->SetBoolField(TEXT("literal_values_equal"),Equal(Previous->TryGetField(TEXT("value")),Row->TryGetField(TEXT("value"))));
            TArray<FString> SharedReceipts;
            for (const auto& Ref:Previous->GetArrayField(TEXT("evidence_event_ids")))
                if (Row->GetArrayField(TEXT("evidence_event_ids")).ContainsByPredicate([&](const auto& E){return E->AsString()==Ref->AsString();}))
                    SharedReceipts.AddUnique(Ref->AsString());
            Contrast->SetArrayField(TEXT("shared_receipts"),Refs(SharedReceipts));
            Perspectives.Add(MakeShared<FJsonValueObject>(Contrast));
        }
        if (!Perspectives.IsEmpty()) Plan->SetArrayField(TEXT("cross_perspective_comparisons"),Perspectives);
        Statements.RemoveAll([&](const auto& Earlier){return Earlier->GetStringField(TEXT("perspective_id"))==Author;});
        Statements.Add(Row);
        if (const auto* Later=Dependents.Find(Key)) Plan->SetArrayField(TEXT("direct_dependent_claims"),Refs(*Later));
        const auto Cited=CitedRecords(Row);
        if (!Cited.IsEmpty()) Plan->SetArrayField(TEXT("explicitly_cited_records"),Refs(Cited));
        TArray<FString> Shared,Unavailable;
        for (const auto& Ref:Row->GetArrayField(TEXT("evidence_event_ids")))
        {
            if (const auto* Other=FirstEvidence.Find(Ref->AsString())) Shared.AddUnique(*Other);
            else FirstEvidence.Add(Ref->AsString(),Key);
        }
        for (const auto& Ref:Row->GetArrayField(TEXT("premises")))
            if (!ById.Contains(Ref->AsString())) Unavailable.AddUnique(Ref->AsString());
        if (!Shared.IsEmpty()) Plan->SetArrayField(TEXT("shared_evidence_with"),Refs(Shared));
        if (!Unavailable.IsEmpty()) Plan->SetArrayField(TEXT("unprojected_premises"),Refs(Unavailable));
        if (const auto* Docs=DocumentsFor.Find(Key)) Plan->SetArrayField(TEXT("documents"),Refs(*Docs));
        if (const auto* Questions=QuestionsFor.Find(Key))
        {
            Plan->SetArrayField(TEXT("mysteries"),Refs(*Questions));
            FOGKnowledgeFactRecord Fact; bool Found=false,Visible=false;
            const auto Claim=Id(Row,TEXT("id"));
            if (!Store.TryReadKnowledgeFact(Viewer,TEXT("narrative.assertion"),Claim,Found,Fact,Error)) return false;
            if (Found && Fact.OwnerEntityId==Viewer && Fact.SubjectEntityId==Claim &&
                !FOGNarrativeAuthorshipService::VerifyKnowledgeFact(Store,Fact,Tick,Visible,Error)) return false;
            if (Visible) Plan->SetStringField(TEXT("observation_receipt"),Fact.SourceEventId.ToString());
            // Only disclosure to this particular perspective is resolved.
            // Ambiguity and the continued existence of other paths are intact.
            Plan->SetStringField(TEXT("viewer_discovery"),Visible?TEXT("resolved"):
                Live.Contains(Key)?TEXT("active"):Potential.Contains(Key)?TEXT("candidate"):TEXT("dormant_in_projection"));
        }
        if (!Plan->Values.IsEmpty()) Attach(Row,Plan);
    }
    // A later original passage may refer to a distant earlier passage via
    // its actual authorship receipt, independently of shared subject matter.
    // These are direct citation edges, not a judgment of literary quality.
    for (const auto& Value:Documents)
    {
        const auto Doc=Value->AsObject();
        const auto Cited=CitedRecords(Doc);
        if (Cited.IsEmpty()) continue;
        auto Plan=MakeShared<FJsonObject>();
        Plan->SetArrayField(TEXT("explicitly_cited_records"),Refs(Cited));
        Attach(Doc,Plan);
    }
    return true;
}
#include "OGNarrativeOpening.inl"

bool OpeningAnchorState(IOGWorldStore& Store,const FOGEntityId& Player,int64 Tick,FObject& Out,FString& Error)
{
    Out.Reset();
    bool Local=false; FOGEntityId Body;
    if (!OGNarrativePlayerControl::Selected(Store,Player,Tick,Local,Body,Error)) return false;
    if (!Local || !Body.IsValid()) return true;
    bool Found=false; FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Body,Found,Presence,Error)) return false;
    if (!Found || !OGNarrativePlayerControl::PresentAt(Presence,Body,Tick)) return true;
    FOGLocationRecord Location;
    if (!Store.TryReadLocation(Presence.LocationId,Found,Location,Error)) return false;
    if (!Found || !Location.bPhysicallyAccessible || Location.LocationId!=Presence.LocationId ||
        Location.CreatedWorldTick>Tick || Location.LatestGeometryWorldTick>Tick) return true;
    Out=MakeShared<FJsonObject>();
    Out->SetStringField(TEXT("body_id"),Body.ToString());
    Out->SetStringField(TEXT("location_id"),Location.LocationId.ToString());
    Out->SetStringField(TEXT("kind"),Location.Kind.ToString());
    Out->SetStringField(TEXT("geometry_tick"),LexToString(Location.LatestGeometryWorldTick));
    Out->SetStringField(TEXT("presence_tick"),LexToString(Presence.UpdatedWorldTick));
    Out->SetStringField(TEXT("movement_context"),Presence.MovementContext.ToString());
    return true;
}

// The original player event is the only initial biography supplied here.
// An absent body or an unplaced World is an incomplete stage, never a seed
// for invented location, amnesia, inventory or a compulsory starting action.
bool ProjectOpening(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FOGEntityId& Viewer,
    const FOGStrategicRuleContext& C,const FObject& Out,int32& Count,int64& Bytes,bool& Complete,FString& Error)
{
    if (D.Perspective!=EOGIntelligencePerspective::WorldAuthor || D.Responsibility!=TEXT("opening_author")) return true;
    FString CauseType;
    if (!C.Facts || !C.Facts->TryGetStringField(TEXT("source_event_type"),CauseType) || CauseType!=TEXT("ruler.created")) return true;
    FOGWorldEvent Origin; bool Verified=false;
    if (!Event(Store,Id(C.Facts,TEXT("source_event_id")),C.WorldTick,Origin,Error) ||
        !PlayerOrigin(Store,Viewer,Origin,Verified,Error)) return false;
    if (!Verified) return true;
    auto Frame=MakeShared<FJsonObject>();
    Frame->SetStringField(TEXT("viewer_id"),Viewer.ToString());
    Frame->SetStringField(TEXT("origin_event_id"),Origin.EventId.ToString());
    Frame->SetStringField(TEXT("identity"),TEXT("player_self"));
    Frame->SetBoolField(TEXT("imposed_biography"),false);
    Frame->SetBoolField(TEXT("compulsory_amnesia"),false);
    Frame->SetBoolField(TEXT("compulsory_route"),false);
    FObject Anchor;
    if (!OpeningAnchorState(Store,Viewer,C.WorldTick,Anchor,Error)) return false;
    if (Anchor) Frame->SetObjectField(TEXT("physical_anchor"),Anchor);
    Frame->SetBoolField(TEXT("placed"),Anchor.IsValid());
    Out->SetObjectField(TEXT("opening_frame"),Frame);

    const FObject* Snapshot=nullptr;
    if (!C.Facts->TryGetObjectField(TEXT("perspective"),Snapshot)) return false;
    FValues Options,Present;
    TArray<FOGEntityId> Speakers;
    const FValues* Participants=nullptr;
    if (Anchor && (*Snapshot)->TryGetArrayField(TEXT("participants"),Participants) && Participants)
    {
        for (const auto& Value:*Participants)
        {
            if (!Value || Value->Type!=EJson::Object) return false;
            const auto Person=Value->AsObject();
            const auto Kind=Person->GetStringField(TEXT("kind"));
            if (Kind!=TEXT("ruler") && Kind!=TEXT("npc") && Kind!=TEXT("character_manifestation")) continue;
            const auto Candidate=Id(Person,TEXT("id")); bool Here=false;
            if (!OpeningParticipant(Store,Candidate,Id(Anchor,TEXT("location_id")),C.WorldTick,Here,Error)) return false;
            if (!Here || Speakers.Contains(Candidate)) continue;
            if (Count>=D.MaximumAuthorshipRecords || D.MaximumAuthorshipBytes-Bytes<40) { Complete=false; break; }
            ++Count; Bytes+=40; Speakers.Add(Candidate);
            Present.Add(MakeShared<FJsonValueString>(Candidate.ToString()));
        }
    }
    Frame->SetArrayField(TEXT("present_subject_ids"),Present);
    Frame->SetArrayField(TEXT("cue_options"),Options);
    auto* Library=UOGDefinitionLibrary::Get();
    const FValues* Content=nullptr;
    if (!Library || !(*Snapshot)->TryGetArrayField(TEXT("installed_content"),Content)) return true;
    for (const auto& Entry:*Content)
    {
        const auto Source=Entry->AsObject();
        if (Source->GetStringField(TEXT("definition_system"))!=TEXT("narrative_presentation")) continue;
        const FString IdText=Source->GetStringField(TEXT("definition_id"));
        auto* Asset=Cast<UOGNarrativePresentationDefinition>(Library->Resolve(
            UOGNarrativePresentationDefinition::SystemId(),FOGContentId(IdText)));
        if (!Asset) { Complete=false; continue; }
        TMap<FString,FString> Transcripts;
        if (!OGNarrativeSourceTranscript::Read(Source->GetObjectField(TEXT("meaning")),Asset,Transcripts,Error)) return false;
        for (const auto& Cue:Asset->Cues)
        {
            if (Count>=D.MaximumAuthorshipRecords || Bytes>=D.MaximumAuthorshipBytes)
            { Complete=false; Frame->SetArrayField(TEXT("cue_options"),Options); return true; }
            if (Cue.DialogueId.IsValid() || (!Anchor && (Cue.Voice.bSpatial || Cue.bCameraEnabled))) continue;
            bool Narrator=false;
            if (!FOGNarrativeDeliveryEvidence::MatchesSpeakerAt(Store,{},Cue,C.WorldTick,Narrator,Error)) return false;
            FValues Eligible;
            for (const auto& Speaker:Speakers)
            {
                bool Same=false;
                if (!FOGNarrativeDeliveryEvidence::MatchesSpeakerAt(Store,Speaker,Cue,C.WorldTick,Same,Error)) return false;
                if (Same) Eligible.Add(MakeShared<FJsonValueString>(Speaker.ToString()));
            }
            if (!Narrator && Eligible.IsEmpty()) continue;
            auto Option=MakeShared<FJsonObject>();
            Option->SetBoolField(TEXT("narrator"),Narrator);
            Option->SetArrayField(TEXT("speaker_ids"),Eligible);
            Option->SetStringField(TEXT("admission_id"),Source->GetStringField(TEXT("admission_id")));
            if (const auto* Transcript=Transcripts.Find(Cue.TranscriptSha256)) Option->SetStringField(TEXT("transcript"),*Transcript);
            Option->SetStringField(TEXT("presentation_id"),IdText);
            Option->SetStringField(TEXT("semantic_revision"),Source->GetStringField(TEXT("semantic_revision")));
            Option->SetStringField(TEXT("line_key"),Cue.CueId.ToString());
            Option->SetStringField(TEXT("transcript_sha256"),Cue.TranscriptSha256);
            Option->SetStringField(TEXT("spoken_language"),Cue.SpokenLanguage.ToString());
            if (Cue.SpeakerIdentity.IsValid()) Option->SetStringField(TEXT("speaker_identity"),Cue.SpeakerIdentity.ToString());
            if (Cue.SpeakerVersionId.IsValid()) Option->SetStringField(TEXT("speaker_version"),Cue.SpeakerVersionId.ToString());
            if (!Cue.VoiceFamily.IsNone()) Option->SetStringField(TEXT("voice_family"),Cue.VoiceFamily.ToString());
            Option->SetBoolField(TEXT("spatial"),Cue.Voice.bSpatial);
            if (Cue.bCameraEnabled) Option->SetNumberField(TEXT("camera_seconds"),Cue.CameraSeconds);
            const int64 Size=FTCHARToUTF8(*Encode(Option)).Length();
            if (Size>D.MaximumAuthorshipBytes-Bytes) { Complete=false; continue; }
            ++Count; Bytes+=Size; Options.Add(MakeShared<FJsonValueObject>(Option));
        }
    }
    Frame->SetArrayField(TEXT("cue_options"),Options);
    return true;
}
bool SourceSnapshot(UDataAsset* Source,FString& Out,FString& Error)
{
    if (!Source || !FJsonObjectConverter::UStructToJsonObjectString(Source->GetClass(),Source,Out,0,0))
    { Error=TEXT("Original narrative media requires an actual retained definition."); return false; }
    return true;
}
bool VerifyDocument(IOGWorldStore& Store,const FOGEntityId& Document,const FObject& State,int64 Tick,FString& Error)
{
    FOGWorldEvent Receipt; int64 Created=0;
    if (!OGNarrativeCausality::Created(State,Created,Error) ||
        !Event(Store,Id(State,TEXT("receipt_id")),Tick,Receipt,Error) || Receipt.WorldTick!=Created ||
        Receipt.EventType!=TEXT("narrative.authored") ||
        Receipt.PrimaryEntity!=Id(State,TEXT("viewer_id")) || !Receipt.RelatedEntities.Contains(Document)) return false;
    FObject Payload;
    return Parse(Receipt.PayloadJson,Payload,Error) && Equal(MakeShared<FJsonValueObject>(Payload),MakeShared<FJsonValueObject>(State));
}
#include "OGNarrativeDevelopment.inl"

// A document addressed to an individual is not a memory. Reconstruct only
// the observations for which that individual still owns an exact receipt.
// In particular an undisclosed line, its choices and the author's evidence
// must never enter a psychology invocation.
bool IndividualDiscourse(IOGWorldStore& Store,const FOGEntityId& Document,const FOGEntityId& Viewer,
    int64 Tick,const FPresentedAddresses& Observations,FObject& State,FString& Error)
{
    if (!VerifyDocument(Store,Document,State,Tick,Error)) return false;
    FValues Observed;
    for (const auto& Value:State->GetArrayField(TEXT("lines")))
    {
        const auto Line=Value->AsObject();
        const auto& References=Line->GetArrayField(TEXT("claim_refs"));
        if (References.IsEmpty()) continue;
        FValues Granted;
        for (const auto& Ref:References)
        {
            FGuid Guid;
            if (!FGuid::Parse(Ref->AsString(),Guid)) return false;
            const FOGEntityId Claim(Guid);
            FOGKnowledgeFactRecord Fact; bool Visible=false;
            if (!ObservedBy(Store,Observations,Viewer,Claim,Document,Tick,Visible,Fact,Error)) return false;
            if (!Visible) continue;
            FOGWorldEvent Receipt; FObject Body;
            if (!Event(Store,Fact.SourceEventId,Tick,Receipt,Error) || !Parse(Receipt.PayloadJson,Body,Error)) return false;
            if (Body->GetStringField(TEXT("line_id"))==Line->GetStringField(TEXT("key"))) Granted.Add(Ref);
        }
        if (Granted.Num()!=References.Num()) continue;
        auto Seen=MakeShared<FJsonObject>();
        for (const TCHAR* Key:{TEXT("key"),TEXT("text"),TEXT("speaker_id")})
            if (Line->HasField(Key)) Seen->SetField(Key,Line->TryGetField(Key));
        Seen->SetArrayField(TEXT("claim_refs"),Granted);
        Observed.Add(MakeShared<FJsonValueObject>(Seen));
    }
    if (Observed.IsEmpty()) { State.Reset(); return true; }
    auto Memory=MakeShared<FJsonObject>();
    for (const TCHAR* Key:{TEXT("kind"),TEXT("viewer_id"),TEXT("location_id"),TEXT("player_only")})
        if (State->HasField(Key)) Memory->SetField(Key,State->TryGetField(Key));
    Memory->SetArrayField(TEXT("lines"),Observed);
    Memory->SetBoolField(TEXT("observations_only"),true);
    State=Memory;
    return true;
}
}

bool FOGNarrativeAuthorshipService::ReadTruth(IOGWorldStore& Store,FName Scope,const FOGEntityId& Subject,
    FName Predicate,int64 Tick,TSharedPtr<FJsonValue>& Out,FOGEntityId& Receipt,FString& Error)
{
    Out.Reset(); Receipt={}; bool Found=false; FObject Index; int64 Updated=0;
    if (Scope.IsNone() || !Subject.IsValid() || Predicate.IsNone())
    { Error=TEXT("Narrative truth requires its declared causal scope, subject and predicate."); return false; }
    if (!Read(Store,TruthId(Scope,Subject,Predicate),TEXT("narrative_truth"),Index,Found,Error)) return false;
    if (!Found) return true;
    FObject Claim; const auto ClaimEntity=Id(Index,TEXT("claim_id"));
    if (!ClaimEntity.IsValid() || Id(Index,TEXT("subject_id"))!=Subject ||
        Index->GetStringField(TEXT("scope"))!=Scope.ToString() || Index->GetStringField(TEXT("predicate"))!=Predicate.ToString() ||
        !Read(Store,ClaimEntity,TEXT("narrative_assertion"),Claim,Found,Error,&Updated) || !Found) return false;
    if (Updated>Tick) return true;
    const FString Status=Claim->GetStringField(TEXT("status"));
    if ((Status!=TEXT("foundation") && Status!=TEXT("constructed")) ||
        Claim->GetStringField(TEXT("scope"))!=Scope.ToString() || Id(Claim,TEXT("subject_id"))!=Subject ||
        Claim->GetStringField(TEXT("predicate"))!=Predicate.ToString())
    { Error=TEXT("A retained semantic truth lost its original authority."); return false; }
    Receipt=Id(Claim,TEXT("receipt_id")); FOGWorldEvent Evidence;
    if (!Event(Store,Receipt,Tick,Evidence,Error) || Evidence.EventType!=TEXT("narrative.assertion_established") ||
        Evidence.WorldTick!=Updated || Evidence.PrimaryEntity!=Id(Claim,TEXT("perspective_id")) ||
        !Evidence.RelatedEntities.Contains(ClaimEntity)) return false;
    FObject Body;
    if (!Parse(Evidence.PayloadJson,Body,Error) || !Equal(MakeShared<FJsonValueObject>(Body),MakeShared<FJsonValueObject>(Claim))) return false;
    Out=Claim->TryGetField(TEXT("value")); return Out.IsValid();
}

bool FOGNarrativeAuthorshipService::Project(const UOGIntelligenceDefinition& D,const FOGEntityId& Perspective,
    const FOGEntityId& Thread,const FOGStrategicRuleContext& C,FObject& Out,FString& Error) const
{
    Out=MakeShared<FJsonObject>(); Out->SetStringField(TEXT("schema"),TEXT("noworld.authorship-context.v1"));
    Out->SetStringField(TEXT("scope"),D.AuthorshipScope.ToString());
    FValues Rules,Claims,Documents,Mysteries;
    for (const auto& R:D.AuthorshipRules)
    {
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("id"),R.RuleId.ToString()); Row->SetStringField(TEXT("meaning"),R.Meaning.ToString());
        auto Names=[](const TArray<FName>& Values){FValues Result; for (FName Name:Values) Result.Add(MakeShared<FJsonValueString>(Name.ToString())); return Result;};
        Row->SetArrayField(TEXT("claim_predicates"),Names(R.ClaimPredicates)); Row->SetArrayField(TEXT("subject_kinds"),Names(R.SubjectKinds));
        Row->SetArrayField(TEXT("document_kinds"),Names(R.DocumentKinds)); Row->SetBoolField(TEXT("constructed_truth"),R.bAllowConstructedTruth);
        Row->SetBoolField(TEXT("hypotheses"),R.bAllowHypotheses); Row->SetBoolField(TEXT("ambiguity"),R.bAllowMetaphysicalAmbiguity);
        Row->SetBoolField(TEXT("mysteries"),R.bAllowMysteries); Row->SetBoolField(TEXT("player_only_perspective"),R.bAllowPlayerOnlyPerspective);
        Row->SetBoolField(TEXT("teaches_presented_claims"),R.bTeachPresentedClaims);
        Row->SetArrayField(TEXT("player_choice_commands"),Names(R.PlayerChoiceCommands));
        if (!R.FoundationValueJson.IsEmpty() && D.Perspective==EOGIntelligencePerspective::WorldAuthor)
        { FObject Foundation; if (!Parse(R.FoundationValueJson,Foundation,Error)) return false; Row->SetObjectField(TEXT("foundation"),Foundation); }
        Rules.Add(MakeShared<FJsonValueObject>(Row));
    }
    Out->SetArrayField(TEXT("rules"),Rules);
    if (D.Perspective==EOGIntelligencePerspective::WorldAuthor)
    {
        FValues Observed;
        for (const FName Type:D.ObservedEventTypes) Observed.Add(MakeShared<FJsonValueString>(Type.ToString()));
        Out->SetArrayField(TEXT("observed_event_types"),Observed);
    }
    FObject Choices;
    if (!ProjectCommandOptions(D,Perspective,C,Choices,Error)) return false;
    Out->SetObjectField(TEXT("command_options"),Choices);
    FPresentedAddresses Observations;
    const FObject* Snapshot=nullptr;
    if (D.Perspective!=EOGIntelligencePerspective::WorldAuthor &&
        C.Facts && C.Facts->TryGetObjectField(TEXT("perspective"),Snapshot))
    {
        const FValues* Knowledge=nullptr;
        if ((*Snapshot)->TryGetArrayField(TEXT("knowledge"),Knowledge))
            for (const auto& Entry:*Knowledge)
            {
                const auto Fact=Entry->AsObject();
                const FName Key(*Fact->GetStringField(TEXT("key")));
                if (OGNarrativeBelief::Presented(Key) && D.ContextFactKeys.Contains(Key))
                    Observations.FindOrAdd(Id(Fact,TEXT("subject"))).Add(Key,Id(Fact,TEXT("source_event")));
            }
    }
    int32 Count=0; int64 Bytes=0; bool Complete=true;
    FObject Decision;
    if (!ProjectDecision(D,Perspective,C,Decision,Error)) return false;
    if (Decision)
    {
        const int64 Extent=FTCHARToUTF8(*Encode(Decision)).Length();
        if (Extent<=D.MaximumAuthorshipBytes)
        {
            Out->SetObjectField(TEXT("player_decision"),Decision); ++Count; Bytes+=Extent;
        }
        else { Complete=false; Decision.Reset(); }
    }
    TSet<FString> LinkedClaims,LinkedReceipts;
    const auto Cause=Id(C.Facts,TEXT("source_event_id"));
    // An actual personal disclosure can revive a distant author's dependency
    // even when a page of more recent ambient history would otherwise hide it.
    FOGEntityId NewlySeen,SeenDocument;
    FString CauseType;
    if (D.Perspective==EOGIntelligencePerspective::WorldAuthor && Cause.IsValid() &&
        C.Facts->TryGetStringField(TEXT("source_event_type"),CauseType) && CauseType==TEXT("narrative.claim_disclosed"))
    {
        FOGWorldEvent Disclosure; FObject Body;
        if (!Event(Store,Cause,C.WorldTick,Disclosure,Error) || Disclosure.EventType!=TEXT("narrative.claim_disclosed") ||
            !Parse(Disclosure.PayloadJson,Body,Error)) return false;
        const auto Claim=Id(Body,TEXT("claim_id"));
        if (Disclosure.PrimaryEntity==Perspective && Claim.IsValid())
        {
            for (FName Key:{FName(TEXT("narrative.assertion")),FName(TEXT("narrative.testimony"))})
            {
                bool Found=false,Known=false; FOGKnowledgeFactRecord Fact;
                if (!Store.TryReadKnowledgeFact(Perspective,Key,Claim,Found,Fact,Error)) return false;
                if (!Found || Fact.FactKey!=Key || Fact.SubjectEntityId!=Claim ||
                    Fact.OwnerEntityId!=Perspective || Fact.SourceEventId!=Cause) continue;
                if (!VerifyKnowledgeFact(Store,Fact,C.WorldTick,Known,Error)) return false;
                if (Known)
                {
                    NewlySeen=Claim; SeenDocument=Fact.SourceEntityId;
                    LinkedClaims.Add(Claim.ToString()); break;
                }
            }
        }
    }
    FOGWorldEvent CurrentCause;
    if (D.Perspective==EOGIntelligencePerspective::WorldAuthor && Cause.IsValid() &&
        !Event(Store,Cause,C.WorldTick,CurrentCause,Error)) return false;
    // Select live responsibilities first and then walk their premise closure,
    // keeping remote, old evidence reachable when local history is dense.
    for (FName Kind:{FName(TEXT("narrative_mystery")),FName(TEXT("narrative_document")),FName(TEXT("narrative_assertion"))})
    {
        if (D.Perspective!=EOGIntelligencePerspective::WorldAuthor && Kind==TEXT("narrative_mystery")) continue;
        auto ReadProjected=[&](const FOGEntityId& Entity,FObject& Output,int64& Updated)
        {
            Output.Reset();
            FObject State; bool Found=false;
            if (!Read(Store,Entity,Kind,State,Found,Error,&Updated)) return false;
            if (!Found || Updated>C.WorldTick || State->GetStringField(TEXT("scope"))!=D.AuthorshipScope.ToString()) return true;
            if (D.Perspective!=EOGIntelligencePerspective::WorldAuthor)
            {
                // Private individual interpretations remain private. A display
                // viewed only by the player is not the protagonist's knowledge.
                bool PlayerOnly=false; State->TryGetBoolField(TEXT("player_only"),PlayerOnly);
                if (Kind==TEXT("narrative_assertion"))
                {
                    if (State->GetStringField(TEXT("status"))!=TEXT("hypothesis") ||
                        Id(State,TEXT("perspective_id"))!=Perspective || Id(State,TEXT("thread_id"))!=Thread)
                    {
                        if (!Observations.Contains(Entity)) return true;
                        FOGKnowledgeFactRecord Fact; bool Visible=false;
                        if (!ObservedBy(Store,Observations,Perspective,Entity,{},C.WorldTick,Visible,Fact,Error)) return false;
                        if (!Visible) return true;
                        auto Learned=MakeShared<FJsonObject>();
                        for (const TCHAR* Key:{TEXT("subject_id"),TEXT("predicate"),TEXT("value")})
                            Learned->SetField(Key,State->TryGetField(Key));
                        Learned->SetStringField(TEXT("status"),Fact.FactKey==TEXT("narrative.testimony")?TEXT("reported"):TEXT("observed"));
                        Learned->SetStringField(TEXT("belief"),Fact.BeliefState.ToString());
                        Learned->SetNumberField(TEXT("confidence_bps"),Fact.ConfidenceBps);
                        Learned->SetStringField(TEXT("receipt_id"),Fact.SourceEventId.ToString());
                        Learned->SetBoolField(TEXT("observations_only"),true);
                        State=Learned; Updated=Fact.UpdatedWorldTick;
                    }
                }
                else if (Kind==TEXT("narrative_document"))
                {
                    if (PlayerOnly || Id(State,TEXT("viewer_id"))!=Perspective || Observations.IsEmpty()) return true;
                    if (!IndividualDiscourse(Store,Entity,Perspective,C.WorldTick,Observations,State,Error)) return false;
                    if (!State) return true;
                }
                else return true;
            }
            Output=MoveTemp(State); return true;
        };
        const bool Author=D.Perspective==EOGIntelligencePerspective::WorldAuthor;
        auto IsPrimary=[&](const FOGEntityId& Entity,const FObject& State,bool& Primary)
        {
            Primary=(NewlySeen.IsValid() && (Entity==SeenDocument || Id(State,TEXT("claim_ref"))==NewlySeen ||
                HasReference(State,TEXT("premises"),NewlySeen))) ||
                (Cause.IsValid() && Id(State,TEXT("source_event_id"))==Cause) ||
                HasReference(State,TEXT("evidence_event_ids"),Cause) ||
                LinkedClaims.Contains(Entity.ToString()) || LinkedReceipts.Contains(Id(State,TEXT("receipt_id")).ToString()) ||
                (Decision && Id(Decision,TEXT("document_id"))==Entity);
            return !Author || Kind!=TEXT("narrative_document") ||
                OGNarrativeDevelopment::Nominate(Store,Entity,State,Perspective,CurrentCause,C.WorldTick,Primary,Error);
        };
        const int32 RemainingKinds=Kind==TEXT("narrative_mystery")?3:Kind==TEXT("narrative_document")?2:1;
        // Projected discovery/actual opening cues must not be crowded out
        // by the last unbounded set of ambient claims. These are shares of
        // the installed work envelope, never a lifetime content budget.
        const bool Offers=Author && (!Mysteries.IsEmpty() || D.Responsibility==TEXT("opening_author"));
        const int32 Groups=RemainingKinds+(Offers?1:0);
        const int32 KindLimit=FMath::Max(1,(D.MaximumAuthorshipRecords-Count)/Groups);
        const int64 KindByteLimit=FMath::Max<int64>(1,(D.MaximumAuthorshipBytes-Bytes)/(Groups+(Author?1:0)));
        TArray<OGNarrativeHistory::FRetained> Relevant;
        if (!OGNarrativeHistory::Select(Store,Kind,Thread,Perspective,Author && Kind==TEXT("narrative_assertion"),
            KindLimit,KindByteLimit,D.MaximumAuthorshipBytes-Bytes,ReadProjected,IsPrimary,Relevant,Complete,Error)) return false;
        int32 KindCount=0; int64 KindBytes=0;
        for (const auto& Retained:Relevant)
        {
            const auto& Entity=Retained.Entity; const auto& State=Retained.State;
            const int64 Extent=FTCHARToUTF8(*Encode(State)).Length();
            if (KindCount>=KindLimit || (KindCount>0 && Extent>KindByteLimit-KindBytes) ||
                Count>=D.MaximumAuthorshipRecords || Extent>D.MaximumAuthorshipBytes-Bytes) { Complete=false; continue; }
            if (D.Perspective==EOGIntelligencePerspective::WorldAuthor)
            {
                const FName Expected=Kind==TEXT("narrative_document")?FName(TEXT("narrative.authored")):
                    Kind==TEXT("narrative_mystery")?FName(TEXT("narrative.mystery_constructed")):FName(TEXT("narrative.assertion_established"));
                FOGWorldEvent Actual; FObject Body;
                if (!Event(Store,Id(State,TEXT("receipt_id")),C.WorldTick,Actual,Error) ||
                    Actual.EventType!=Expected || Actual.WorldTick!=Retained.Tick || !Actual.RelatedEntities.Contains(Entity) ||
                    Actual.PrimaryEntity!=Id(State,Kind==TEXT("narrative_document")?TEXT("viewer_id"):TEXT("perspective_id")) ||
                    !Parse(Actual.PayloadJson,Body,Error) || !Equal(MakeShared<FJsonValueObject>(Body),MakeShared<FJsonValueObject>(State)))
                { if (Error.IsEmpty()) Error=TEXT("Narrative history no longer matches its causal receipt."); return false; }
            }
            ++KindCount; KindBytes+=Extent; ++Count; Bytes+=Extent; auto Row=Copy(State); Row->SetStringField(TEXT("id"),Entity.ToString());
            if (D.Perspective==EOGIntelligencePerspective::WorldAuthor)
                for (const auto& Ref:State->GetArrayField(TEXT("evidence_event_ids"))) LinkedReceipts.Add(Ref->AsString());
            if (Kind==TEXT("narrative_assertion")) Claims.Add(MakeShared<FJsonValueObject>(Row));
            else if (Kind==TEXT("narrative_document"))
            {
                if (Author)
                {
                    const int64 Before=Bytes;
                    if (!OGNarrativeDevelopment::Project(Store,Entity,Row,CurrentCause,C.WorldTick,
                        D.MaximumAuthorshipBytes,Bytes,Complete,LinkedClaims,Error)) return false;
                    KindBytes+=Bytes-Before;
                }
                Documents.Add(MakeShared<FJsonValueObject>(Row));
                for (const auto& Line:Row->GetArrayField(TEXT("lines")))
                    for (const auto& Ref:Line->AsObject()->GetArrayField(TEXT("claim_refs"))) LinkedClaims.Add(Ref->AsString());
            }
            else
            {
                LinkedClaims.Add(Row->GetStringField(TEXT("claim_ref")));
                FValues Paths; const FValues* Stored=nullptr;
                if (!Row->TryGetArrayField(TEXT("paths"),Stored)) return false;
                for (const auto& Path:*Stored)
                {
                    auto P=Copy(Path->AsObject()); bool Available=false;
                    const FObject* RetainedProof=nullptr;
                    if (P->TryGetObjectField(TEXT("witness_route"),RetainedProof))
                    {
                        FObject Current;
                        if (!WitnessRoute(Store,Id(Row,TEXT("claim_ref")),Id(P,TEXT("subject_id")),Perspective,C.WorldTick,Current,Error)) return false;
                        if (!Current || Id(*RetainedProof,TEXT("viewer_id"))!=Perspective ||
                            ((*RetainedProof)->HasField(TEXT("witness_life_id")) &&
                             (Id(Current,TEXT("witness_life_id"))!=Id(*RetainedProof,TEXT("witness_life_id")) ||
                              Id(Current,TEXT("viewer_life_id"))!=Id(*RetainedProof,TEXT("viewer_life_id")))) ||
                            Id(Current,TEXT("location_id"))!=Id(*RetainedProof,TEXT("location_id")) ||
                            !Equal(Current->TryGetField(TEXT("knowledge_witness")),(*RetainedProof)->TryGetField(TEXT("knowledge_witness"))))
                        {
                            P->SetBoolField(TEXT("currently_available"),false); P->RemoveField(TEXT("availability_json"));
                            Paths.Add(MakeShared<FJsonValueObject>(P)); continue;
                        }
                    }
                    else if (P->TryGetObjectField(TEXT("trace_route"),RetainedProof))
                    {
                        bool Present=false;
                        if (!ReopenTrace(Store,Id(Row,TEXT("claim_ref")),Perspective,*RetainedProof,C.WorldTick,Present,Error)) return false;
                        if (!Present || Id(P,TEXT("subject_id"))!=Perspective ||
                            P->GetStringField(TEXT("key"))!=LeadKey(*RetainedProof))
                        {
                            P->SetBoolField(TEXT("currently_available"),false); P->RemoveField(TEXT("availability_json"));
                            Paths.Add(MakeShared<FJsonValueObject>(P)); continue;
                        }
                    }
                    auto Input=Copy(P);
                    if (RetainedProof)
                    {
                        Input->RemoveField(TEXT("availability_json")); Input->RemoveField(TEXT("witness_route"));
                        Input->RemoveField(TEXT("trace_route")); Input->RemoveField(TEXT("replacement_for"));
                    }
                    auto PC=CandidateContext(C,Input,Id(P,TEXT("subject_id")),Perspective);
                    if (!FOGStrategicRuleExecution::Evaluate(Store,P->GetStringField(TEXT("availability_json")),PC,Available,Error)) return false;
                    P->SetBoolField(TEXT("currently_available"),Available); P->RemoveField(TEXT("availability_json"));
                    Paths.Add(MakeShared<FJsonValueObject>(P));
                }
                Row->SetArrayField(TEXT("paths"),Paths); Mysteries.Add(MakeShared<FJsonValueObject>(Row));
            }
        }
    }
    if (!ProjectOpening(Store,D,Perspective,C,Out,Count,Bytes,Complete,Error)) return false;
    if (!ProjectAlternatives(Store,D,C,Perspective,Claims,Mysteries,Count,Bytes,Complete,Error)) return false;
    if (D.Perspective==EOGIntelligencePerspective::WorldAuthor &&
        !Composition(Store,Perspective,C.WorldTick,Claims,Documents,Mysteries,D.MaximumAuthorshipBytes,Bytes,Complete,Error)) return false;
    Out->SetArrayField(TEXT("claims"),Claims); Out->SetArrayField(TEXT("documents"),Documents); Out->SetArrayField(TEXT("mysteries"),Mysteries);
    Out->SetBoolField(TEXT("complete"),Complete); Out->SetBoolField(TEXT("absence_is_not_disproof"),true);
    Out->SetStringField(TEXT("projection"),TEXT("bounded_current_working_history")); return true;
}

bool FOGNarrativeAuthorshipService::Apply(const FOGIntelligencePreparedJob& P,const FObject& Proposal,
    const FOGStrategicRuleContext& C,const TMap<FString,FOGEntityId>& AppliedNodes,FString& Error)
{
    const FObject* Authorship=nullptr;
    if (!Proposal->HasField(TEXT("authorship"))) return true;
    if (!Store.IsWriteTransactionActive() || !P.Definition.IsValid() || P.Definition->AuthorshipRules.IsEmpty() ||
        !Proposal->TryGetObjectField(TEXT("authorship"),Authorship))
    { Error=TEXT("Original narrative requires its installed authority and actual canonical transaction."); return false; }
    const auto& D=*P.Definition; FString Schema;
    if (!Keys(*Authorship,{TEXT("schema"),TEXT("claims"),TEXT("documents"),TEXT("mysteries")},Error) ||
        !(*Authorship)->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.intelligence-authorship.v1") ||
        FTCHARToUTF8(*Encode(*Authorship)).Length()>D.MaximumAuthorshipBytes) return false;
    FValues Claims,Documents,Mysteries;
    if (!Array(*Authorship,TEXT("claims"),Claims,Error) || !Array(*Authorship,TEXT("documents"),Documents,Error) ||
        !Array(*Authorship,TEXT("mysteries"),Mysteries,Error) || Claims.Num()+Documents.Num()+Mysteries.Num()>D.MaximumAuthorshipRecords) return false;
    const FObject* Perspective=nullptr;
    if (!C.Facts || !C.Facts->TryGetObjectField(TEXT("perspective"),Perspective)) return false;
    TMap<FString,FName> Participants; TSet<FString> EvidenceIds,VisibleClaims;
    for (const auto& Row:(*Perspective)->GetArrayField(TEXT("participants")))
        Participants.Add(Row->AsObject()->GetStringField(TEXT("id")),FName(*Row->AsObject()->GetStringField(TEXT("kind"))));
    EvidenceIds.Add(P.SourceEventId.ToString());
    for (const auto& Row:(*Perspective)->GetArrayField(TEXT("knowledge"))) EvidenceIds.Add(Row->AsObject()->GetStringField(TEXT("source_event")));
    for (const auto& Pair:AppliedNodes) EvidenceIds.Add(Pair.Value.ToString());
    const FObject* Memory=nullptr;
    if ((*Perspective)->TryGetObjectField(TEXT("authorship_memory"),Memory))
    {
        for (const auto& Row:(*Memory)->GetArrayField(TEXT("claims"))) VisibleClaims.Add(Row->AsObject()->GetStringField(TEXT("id")));
        // Cross-thread authorship can use exact historical evidence, but an
        // individual never gains the hidden underlying receipts by this path.
        if (D.Perspective==EOGIntelligencePerspective::WorldAuthor &&
            !RetainedAuthorshipEvidence(Store,*Memory,D.AuthorshipScope,C.WorldTick,EvidenceIds,Error)) return false;
        const FObject* Decision=nullptr;
        if (D.Perspective==EOGIntelligencePerspective::WorldAuthor && (*Memory)->TryGetObjectField(TEXT("player_decision"),Decision) &&
            Id(*Decision,TEXT("selection_receipt"))==P.SourceEventId)
        {
            EvidenceIds.Add(Id(*Decision,TEXT("command_receipt")).ToString());
            EvidenceIds.Add(Id(*Decision,TEXT("authorship_receipt")).ToString());
        }
    }
    const FObject* History=nullptr;
    if ((*Perspective)->TryGetObjectField(TEXT("thread_memory"),History))
        for (const auto& Row:(*History)->GetArrayField(TEXT("prior_work")))
        {
            const auto Work=Row->AsObject(); FString Value;
            if (Work->TryGetStringField(TEXT("source_event_id"),Value)) EvidenceIds.Add(Value);
            if (Work->TryGetStringField(TEXT("settlement_receipt_id"),Value)) EvidenceIds.Add(Value);
            const FValues* Receipts=nullptr;
            if (Work->TryGetArrayField(TEXT("applied_node_receipts"),Receipts)) for (const auto& Receipt:*Receipts) EvidenceIds.Add(Receipt->AsString());
        }
    auto Evidence=[&](const FObject& Item,FValues& Out)
    {
        FValues Explicit,Nodes; TSet<FString> Seen;
        if (!Array(Item,TEXT("evidence_event_ids"),Explicit,Error) || !Array(Item,TEXT("evidence_nodes"),Nodes,Error)) return false;
        for (const auto& Node:Nodes)
        {
            FString Key; if (!Node->TryGetString(Key)) return false; const auto* Actual=AppliedNodes.Find(Key);
            if (!Actual) { Error=TEXT("Creative evidence cannot cite a proposed action that never executed."); return false; }
            Explicit.Add(MakeShared<FJsonValueString>(Actual->ToString()));
        }
        for (const auto& Value:Explicit)
        {
            FString Text; FGuid G; FOGWorldEvent Actual;
            if (!Value->TryGetString(Text) || !EvidenceIds.Contains(Text) || !FGuid::Parse(Text,G) || !Event(Store,FOGEntityId(G),C.WorldTick,Actual,Error)) return false;
            if (!Seen.Contains(Text)) { Seen.Add(Text); Out.Add(MakeShared<FJsonValueString>(Text)); }
        }
        if (Out.IsEmpty()) { Error=TEXT("Original narrative must retain a real cause, evidence or executed consequence."); return false; }
        return true;
    };
    auto Provenance=[&](const FObject& State,const FOGEntityId& Receipt)
    {
        State->SetStringField(TEXT("scope"),D.AuthorshipScope.ToString()); State->SetStringField(TEXT("thread_id"),P.ThreadId.ToString());
        State->SetStringField(TEXT("perspective_id"),P.PerspectiveId.ToString()); State->SetStringField(TEXT("source_job_id"),P.JobId.ToString());
        State->SetStringField(TEXT("source_event_id"),P.SourceEventId.ToString()); State->SetStringField(TEXT("definition_id"),D.DefinitionId.ToString());
        State->SetStringField(TEXT("definition_fingerprint"),P.DefinitionFingerprint); State->SetStringField(TEXT("source_revision"),D.AsterionSource.Revision);
        State->SetStringField(TEXT("context_stamp"),P.ContextStamp); State->SetStringField(TEXT("created_tick"),LexToString(C.WorldTick));
        State->SetStringField(TEXT("receipt_id"),Receipt.ToString());
    };
    auto Publish=[&](const FOGEntityId& Entity,FName Kind,FName EventType,const FOGEntityId& Principal,const FObject& State)
    {
        FOGWorldEvent E; E.EventId=Id(State,TEXT("receipt_id")); E.EventType=EventType; E.PrimaryEntity=Principal;
        E.RelatedEntities={Entity,P.JobId,P.ThreadId,P.SourceEventId}; E.WorldTick=C.WorldTick; E.bChronicleEligible=false; E.PayloadJson=Encode(State);
        return Immutable(Store,Entity,Kind,C.WorldTick,State,Error) && Store.AppendWorldEvent(E,Error);
    };
    TMap<FString,FOGEntityId> NewClaims; TSet<FString> KeysSeen;
    for (const auto& Value:Claims)
    {
        if (!Value || Value->Type!=EJson::Object) return false; const auto Item=Value->AsObject(); FString Key,Predicate,Status;
        if (!Keys(Item,{TEXT("key"),TEXT("rule_id"),TEXT("subject_id"),TEXT("predicate"),TEXT("value"),TEXT("status"),
            TEXT("premises"),TEXT("evidence_event_ids"),TEXT("evidence_nodes")},Error) ||
            !Item->TryGetStringField(TEXT("key"),Key) || !Token(Key) || KeysSeen.Contains(Key) ||
            !Item->TryGetStringField(TEXT("predicate"),Predicate) || !Item->TryGetStringField(TEXT("status"),Status) || !Item->HasField(TEXT("value"))) return false;
        KeysSeen.Add(Key); const auto* R=Rule(D,Item); const auto Subject=Id(Item,TEXT("subject_id")); const auto* Kind=Participants.Find(Subject.ToString());
        if (!R || !Kind || !R->ClaimPredicates.Contains(FName(*Predicate)) || (!R->SubjectKinds.IsEmpty() && !R->SubjectKinds.Contains(*Kind))) return false;
        const bool Foundation=Status==TEXT("foundation"),Constructed=Status==TEXT("constructed"),Hypothesis=Status==TEXT("hypothesis"),Ambiguous=Status==TEXT("ambiguous");
        if ((!Foundation && !Constructed && !Hypothesis && !Ambiguous) || (Constructed && !R->bAllowConstructedTruth) ||
            (Hypothesis && !R->bAllowHypotheses) || (Ambiguous && !R->bAllowMetaphysicalAmbiguity) ||
            (!Hypothesis && D.Perspective!=EOGIntelligencePerspective::WorldAuthor)) return false;
        if (Foundation)
        {
            FObject Fixed; if (R->FoundationValueJson.IsEmpty() || !Parse(R->FoundationValueJson,Fixed,Error) ||
                !Equal(Fixed->TryGetField(TEXT("value")),Item->TryGetField(TEXT("value"))))
            { Error=TEXT("Established concealed foundations remain the exact installed source's authority."); return false; }
        }
        auto CC=CandidateContext(C,Item,Subject,P.PerspectiveId);
        if (!AdmitRule(Store,*R,CC,false,Error)) return false;
        FValues EvidenceRows,Premises; if (!Evidence(Item,EvidenceRows) || !Array(Item,TEXT("premises"),Premises,Error)) return false;
        if ((Foundation || Constructed) && FName(*Predicate)==TEXT("narrative.origin") &&
            !AdmitsOrigin(Store,Subject,Item,EvidenceRows,C.WorldTick,Error)) return false;
        FValues ResolvedPremises;
        for (const auto& Premise:Premises)
        {
            FString Ref; FGuid G; if (!Premise->TryGetString(Ref)) return false;
            const auto* Local=NewClaims.Find(Ref); const auto Input=Local?*Local:(FGuid::Parse(Ref,G)?FOGEntityId(G):FOGEntityId());
            if (!Input.IsValid() || (!Local && !VisibleClaims.Contains(Ref))) return false;
            FObject Actual; bool Found=false;
            if (!Read(Store,Input,TEXT("narrative_assertion"),Actual,Found,Error) || !Found) return false;
            const auto Type=Actual->GetStringField(TEXT("status"));
            if ((Foundation || Constructed) && Type!=TEXT("foundation") && Type!=TEXT("constructed"))
            { Error=TEXT("Belief or genuine ambiguity cannot be promoted into an established truth premise."); return false; }
            ResolvedPremises.Add(MakeShared<FJsonValueString>(Input.ToString()));
        }
        const auto Entity=ClaimId(P,Key),Receipt=Stable(Entity.ToString()+TEXT(":established"));
        auto State=Copy(Item); State->RemoveField(TEXT("evidence_nodes")); State->SetArrayField(TEXT("evidence_event_ids"),EvidenceRows);
        State->SetArrayField(TEXT("premises"),ResolvedPremises); State->SetStringField(TEXT("schema"),TEXT("noworld.narrative-assertion.v1")); Provenance(State,Receipt);
        if (Foundation || Constructed)
        {
            const auto Index=TruthId(D.AuthorshipScope,Subject,FName(*Predicate)); FObject Existing; bool Found=false;
            if (!Read(Store,Index,TEXT("narrative_truth"),Existing,Found,Error)) return false;
            if (Found && Id(Existing,TEXT("claim_id"))!=Entity)
            { Error=TEXT("A creative proposal cannot replace an established fact or conceal a conflicting foundation."); return false; }
            auto ValueIndex=MakeShared<FJsonObject>(); ValueIndex->SetStringField(TEXT("claim_id"),Entity.ToString());
            ValueIndex->SetStringField(TEXT("scope"),D.AuthorshipScope.ToString()); ValueIndex->SetStringField(TEXT("subject_id"),Subject.ToString());
            ValueIndex->SetStringField(TEXT("predicate"),Predicate);
            if (!Immutable(Store,Index,TEXT("narrative_truth"),C.WorldTick,ValueIndex,Error)) return false;
        }
        if (!Publish(Entity,TEXT("narrative_assertion"),TEXT("narrative.assertion_established"),P.PerspectiveId,State)) return false;
        NewClaims.Add(Key,Entity); VisibleClaims.Add(Entity.ToString());
    }
    auto ResolveClaim=[&](const FString& Ref,FOGEntityId& Out,FObject& State)
    {
        FGuid G; const auto* Local=NewClaims.Find(Ref); Out=Local?*Local:(FGuid::Parse(Ref,G)?FOGEntityId(G):FOGEntityId());
        bool Found=false;
        return Out.IsValid() && (Local || VisibleClaims.Contains(Ref)) && Read(Store,Out,TEXT("narrative_assertion"),State,Found,Error) && Found;
    };
    KeysSeen.Reset();
    for (const auto& Value:Documents)
    {
        if (!Value || Value->Type!=EJson::Object) return false; const auto Item=Value->AsObject(); FString Key,Kind,Title,Presentation;
        bool PlayerOnly=false;
        if (!Keys(Item,{TEXT("key"),TEXT("rule_id"),TEXT("kind"),TEXT("title"),TEXT("viewer_id"),TEXT("location_id"),TEXT("player_only"),
            TEXT("presentation_definition_id"),TEXT("lines"),TEXT("developments"),TEXT("evidence_event_ids"),TEXT("evidence_nodes")},Error) ||
            !Item->TryGetStringField(TEXT("key"),Key) || !Token(Key) || KeysSeen.Contains(Key) || !Item->TryGetStringField(TEXT("kind"),Kind) ||
            !Item->TryGetStringField(TEXT("title"),Title) || Title.IsEmpty() || !Item->TryGetBoolField(TEXT("player_only"),PlayerOnly)) return false;
        KeysSeen.Add(Key); const auto* R=Rule(D,Item); const auto Viewer=Id(Item,TEXT("viewer_id")),Location=Id(Item,TEXT("location_id"));
        const FObject* Frame=nullptr;
        const bool Initial=FName(*Kind)==TEXT("opening");
        bool BoundAnchor=false;
        if (Initial)
        {
            FOGWorldEvent Origin; bool Verified=false;
            if (D.Perspective!=EOGIntelligencePerspective::WorldAuthor || D.Responsibility!=TEXT("opening_author") ||
                !Memory || !(*Memory)->TryGetObjectField(TEXT("opening_frame"),Frame) || !Frame || !*Frame ||
                Viewer!=P.PerspectiveId || Id(*Frame,TEXT("viewer_id"))!=Viewer || Id(*Frame,TEXT("origin_event_id"))!=P.SourceEventId ||
                !Event(Store,P.SourceEventId,C.WorldTick,Origin,Error) || !PlayerOrigin(Store,Viewer,Origin,Verified,Error) || !Verified)
            { if (Error.IsEmpty()) Error=TEXT("An opening needs this player's actual requested self-origin."); return false; }
            const FObject* Anchor=nullptr;
            FObject Current;
            if (!OpeningAnchorState(Store,Viewer,C.WorldTick,Current,Error)) return false;
            const bool Captured=(*Frame)->TryGetObjectField(TEXT("physical_anchor"),Anchor);
            if (Captured!=Current.IsValid() || (Captured && (!Anchor || !*Anchor ||
                !Equal(MakeShared<FJsonValueObject>(*Anchor),MakeShared<FJsonValueObject>(Current)))) ||
                (Location.IsValid() && (!Current || Id(Current,TEXT("location_id"))!=Location)))
            { Error=TEXT("The opening's actual physical context has changed."); return false; }
            BoundAnchor=Location.IsValid();
        }
        if (!R || !Participants.Contains(Viewer.ToString()) || !R->DocumentKinds.Contains(FName(*Kind)) ||
            (PlayerOnly && (!R->bAllowPlayerOnlyPerspective || D.Perspective!=EOGIntelligencePerspective::WorldAuthor)) ||
            (Item->HasField(TEXT("location_id")) && !Location.IsValid()) ||
            (Location.IsValid() && !BoundAnchor && Participants.FindRef(Location.ToString())!=TEXT("location"))) return false;
        auto DC=CandidateContext(C,Item,P.PerspectiveId,Viewer); if (Location.IsValid()) DC.LocationId=Location;
        if (!AdmitRule(Store,*R,DC,false,Error) || !AdmitRule(Store,*R,DC,true,Error)) return false;
        FValues EvidenceRows,Lines; if (!Evidence(Item,EvidenceRows) || !Array(Item,TEXT("lines"),Lines,Error,true) || Lines.IsEmpty()) return false;
        if (Initial && !EvidenceRows.ContainsByPredicate([&](const auto& E){return E->AsString()==P.SourceEventId.ToString();}))
        { Error=TEXT("The opening must retain the actual player's origin receipt."); return false; }
        if (Lines.Num()>D.MaximumAuthorshipRecords) return false;
        FValues Accepted,Media; TSet<FString> LineKeys,MediaIds;
        bool UsedDefault=false;
        auto MediaSource=[&](const FString& Source)
        {
            if (Source.IsEmpty() || MediaIds.Contains(Source)) return true;
            // A generated asset path is never a native dependency. The selected
            // source must already be a real semantic admission in this context.
            FObject Admission;
            for (const auto& Row:(*Perspective)->GetArrayField(TEXT("installed_content")))
                if (Row->AsObject()->GetStringField(TEXT("definition_system"))==TEXT("narrative_presentation") &&
                    Row->AsObject()->GetStringField(TEXT("definition_id"))==Source) Admission=Row->AsObject();
            if (!Admission) { Error=TEXT("Narrative media must select a retained admitted presentation source."); return false; }
            FOGContentId Admitted;
            if (!FOGIntelligenceContentAdmissionService(Store,Host).ResolveOperand(
                Id(Admission,TEXT("admission_id")),Admission->GetStringField(TEXT("semantic_revision")),
                true,DC,Admitted,Error) || Admitted!=FOGContentId(Source)) return false;
            auto* Library=UOGDefinitionLibrary::Get(); auto* Definition=Library?Library->Resolve(TEXT("narrative_presentation"),FOGContentId(Source)):nullptr;
            if (!Definition) return false; auto Consumer=Library->AcquireConsumer(TEXT("narrative_presentation"),FOGContentId(Source),Definition,Host,Error);
            if (!Consumer) return false;
            FString Snapshot; if (!SourceSnapshot(Definition,Snapshot,Error)) return false;
            auto Binding=MakeShared<FJsonObject>(); Binding->SetStringField(TEXT("system"),TEXT("narrative_presentation")); Binding->SetStringField(TEXT("id"),Source);
            Binding->SetStringField(TEXT("snapshot_json"),Snapshot); Binding->SetStringField(TEXT("admission_id"),Admission->GetStringField(TEXT("admission_id")));
            Binding->SetStringField(TEXT("semantic_revision"),Admission->GetStringField(TEXT("semantic_revision")));
            Media.Add(MakeShared<FJsonValueObject>(Binding)); MediaIds.Add(Source); return true;
        };
        Item->TryGetStringField(TEXT("presentation_definition_id"),Presentation); if (!MediaSource(Presentation)) return false;
        for (const auto& Row:Lines)
        {
            if (!Row || Row->Type!=EJson::Object) return false; const auto Line=Row->AsObject(); FString LineKey,Text,MediaId;
            if (!Keys(Line,{TEXT("key"),TEXT("speaker_id"),TEXT("text"),TEXT("claim_refs"),TEXT("knowledge_witnesses"),TEXT("presentation_id"),TEXT("choices")},Error) ||
                !Line->TryGetStringField(TEXT("key"),LineKey) || !Token(LineKey) || LineKeys.Contains(LineKey) ||
                !Line->TryGetStringField(TEXT("text"),Text) || Text.IsEmpty()) return false;
            LineKeys.Add(LineKey); const auto Speaker=Id(Line,TEXT("speaker_id"));
            if (Line->HasField(TEXT("speaker_id")) && (!Speaker.IsValid() || !Participants.Contains(Speaker.ToString()))) return false;
            if (PlayerOnly && Speaker.IsValid())
            { Error=TEXT("An external player perspective cannot place author-only knowledge in an individual's speech."); return false; }
            if (Initial && Speaker.IsValid())
            {
                bool Here=false;
                if (!BoundAnchor || !HasReference(*Frame,TEXT("present_subject_ids"),Speaker) ||
                    !OpeningParticipant(Store,Speaker,Location,C.WorldTick,Here,Error) || !Here)
                { if (Error.IsEmpty()) Error=TEXT("The opening speaker is not present at the actual stage."); return false; }
            }
            FValues References,Witnesses,Resolved;
            if (!Array(Line,TEXT("claim_refs"),References,Error) || !Array(Line,TEXT("knowledge_witnesses"),Witnesses,Error)) return false;
            FValues Testimony;
            TSet<FOGEntityId> SeenClaims;
            int32 Consumed=0;
            for (const auto& Ref:References)
            {
                FString Name; FOGEntityId Claim; FObject Actual;
                if (!Ref || !Ref->TryGetString(Name) || !ResolveClaim(Name,Claim,Actual) || SeenClaims.Contains(Claim)) return false;
                SeenClaims.Add(Claim);
                if (Speaker.IsValid())
                {
                    bool Known=false,Direct=false;
                    for (const auto& Witness:Witnesses)
                    {
                        if (!Witness || Witness->Type!=EJson::Object) return false;
                        const auto W=Witness->AsObject();
                        FString ClaimRef,FactKey;
                        if (!W->TryGetStringField(TEXT("claim_ref"),ClaimRef) || ClaimRef!=Name) continue;
                        if (!Keys(W,{TEXT("claim_ref"),TEXT("fact_key"),TEXT("subject_id"),TEXT("source_event_id")},Error) ||
                            !W->TryGetStringField(TEXT("fact_key"),FactKey) || FactKey.IsEmpty() || FactKey.Len()>=NAME_SIZE) return false;
                        const auto Receipt=Id(W,TEXT("source_event_id"));
                        bool Exact=false,FirstHand=false; FOGKnowledgeFactRecord Fact;
                        if (!Receipt.IsValid() || !ReadSpeakerClaim(Store,Speaker,FName(*FactKey),Id(W,TEXT("subject_id")),
                            Claim,Actual,C.WorldTick,Fact,Exact,FirstHand,Error) || !Exact || Fact.SourceEventId!=Receipt ||
                            !Fact.FactKey.ToString().Equals(FactKey,ESearchCase::CaseSensitive))
                        { if (Error.IsEmpty()) Error=TEXT("A speaker no longer has the cited exact knowledge."); return false; }
                        Known=true; Direct|=FirstHand; ++Consumed;
                    }
                    if (!Known) { Error=TEXT("A speaking individual must have actual knowledge evidence for a claimed concealed truth."); return false; }
                    if (!Direct) Testimony.Add(MakeShared<FJsonValueString>(Claim.ToString()));
                }
                else if (!PlayerOnly && D.Perspective==EOGIntelligencePerspective::Individual &&
                    Id(Actual,TEXT("perspective_id"))!=P.PerspectiveId) return false;
                Resolved.Add(MakeShared<FJsonValueString>(Claim.ToString()));
            }
            if (Consumed!=Witnesses.Num())
            { Error=TEXT("A knowledge citation has no corresponding spoken claim."); return false; }
            Line->TryGetStringField(TEXT("presentation_id"),MediaId); if (!MediaSource(MediaId)) return false;
            if (Initial && (!MediaId.IsEmpty() || !Presentation.IsEmpty()))
            {
                const FString& Selected=MediaId.IsEmpty()?Presentation:MediaId;
                const auto* Binding=Media.FindByPredicate([&](const auto& Entry)
                { return Entry->AsObject()->GetStringField(TEXT("id"))==Selected; });
                bool Matched=false;
                if (!Binding || !OpeningDelivery(Store,*Frame,Line,(*Binding)->AsObject(),Speaker,BoundAnchor,C.WorldTick,Matched,Error)) return false;
                if (!MediaId.IsEmpty() && !Matched)
                { Error=TEXT("The requested opening cue is not available for this exact line, speaker and stage."); return false; }
                if (Matched && Selected==Presentation) UsedDefault=true;
            }
            auto Output=Copy(Line); Output->SetArrayField(TEXT("claim_refs"),Resolved);
            Output->SetArrayField(TEXT("reported_claim_refs"),Testimony);
            if (!AdmitLineChoices(*R,PlayerOnly,P.PerspectiveId,Viewer,Location,Memory?*Memory:FObject(),Line,Output,Error)) return false;
            Accepted.Add(MakeShared<FJsonValueObject>(Output));
        }
        if (Initial && !Presentation.IsEmpty() && !UsedDefault)
        { Error=TEXT("The opening's presentation must supply an actual compatible line."); return false; }
        const auto Entity=DocumentId(P,Key),Receipt=Stable(Entity.ToString()+TEXT(":authored"));
        auto State=Copy(Item); State->RemoveField(TEXT("evidence_nodes")); State->SetArrayField(TEXT("evidence_event_ids"),EvidenceRows);
        State->SetArrayField(TEXT("lines"),Accepted); State->SetArrayField(TEXT("presentation_sources"),Media);
        State->SetBoolField(TEXT("teaches_presented_claims"),R->bTeachPresentedClaims);
        State->SetStringField(TEXT("presented_knowledge_json"),R->PresentedKnowledgeJson);
        State->SetStringField(TEXT("schema"),TEXT("noworld.narrative-document.v1")); Provenance(State,Receipt);
        TArray<OGNarrativeDevelopment::FClosure> Closures;
        if (!OGNarrativeDevelopment::Admit(Store,D,Memory?*Memory:FObject(),Participants,Entity,State,
                C.WorldTick,ResolveClaim,Closures,Error) ||
            !Publish(Entity,TEXT("narrative_document"),TEXT("narrative.authored"),Viewer,State)) return false;
        for (const auto& Closure:Closures)
            if (!Immutable(Store,Closure.Address,TEXT("narrative_development_closed"),C.WorldTick,Closure.State,Error)) return false;
    }
    KeysSeen.Reset();
    for (const auto& Value:Mysteries)
    {
        if (!Value || Value->Type!=EJson::Object) return false; const auto Item=Value->AsObject(); FString Key,Ref,Mode;
        if (!Keys(Item,{TEXT("key"),TEXT("rule_id"),TEXT("claim_ref"),TEXT("mode"),TEXT("paths"),TEXT("evidence_event_ids"),TEXT("evidence_nodes")},Error) ||
            !Item->TryGetStringField(TEXT("key"),Key) || !Token(Key) || KeysSeen.Contains(Key) || !Item->TryGetStringField(TEXT("claim_ref"),Ref) ||
            !Item->TryGetStringField(TEXT("mode"),Mode)) return false;
        KeysSeen.Add(Key); const auto* R=Rule(D,Item); FOGEntityId Claim; FObject Actual;
        if (!R || !R->bAllowMysteries || D.Perspective!=EOGIntelligencePerspective::WorldAuthor || !ResolveClaim(Ref,Claim,Actual) ||
            (Mode!=TEXT("objective") && Mode!=TEXT("ambiguous")) || (Mode==TEXT("ambiguous") && Actual->GetStringField(TEXT("status"))!=TEXT("ambiguous"))) return false;
        if (Mode==TEXT("objective") && Actual->GetStringField(TEXT("status"))!=TEXT("foundation") &&
            Actual->GetStringField(TEXT("status"))!=TEXT("constructed")) return false;
        FValues Paths,EvidenceRows,Accepted; if (!Evidence(Item,EvidenceRows) || !Array(Item,TEXT("paths"),Paths,Error,true)) return false;
        if (Paths.Num()>D.MaximumAuthorshipRecords) return false;
        TSet<FString> PathKeys;
        for (const auto& ValuePath:Paths)
        {
            if (!ValuePath || ValuePath->Type!=EJson::Object) return false; const auto Path=ValuePath->AsObject(); FString PathKey;
            if (!Keys(Path,{TEXT("key"),TEXT("rule_id"),TEXT("subject_id"),TEXT("evidence_event_ids"),TEXT("evidence_nodes")},Error) ||
                !Path->TryGetStringField(TEXT("key"),PathKey) || !Token(PathKey) || PathKeys.Contains(PathKey)) return false;
            PathKeys.Add(PathKey); const auto* PathRule=Rule(D,Path); const auto Subject=Id(Path,TEXT("subject_id"));
            if (!PathRule || !Participants.Contains(Subject.ToString()) ||
                (!PathRule->SubjectKinds.IsEmpty() && !PathRule->SubjectKinds.Contains(Participants.FindRef(Subject.ToString())))) return false;
            auto PC=CandidateContext(C,Path,Subject,P.PerspectiveId);
            if (!AdmitRule(Store,*PathRule,PC,false,Error)) return false;
            FValues PathEvidence; if (!Evidence(Path,PathEvidence)) return false;
            auto Output=Copy(Path); Output->RemoveField(TEXT("evidence_nodes")); Output->SetArrayField(TEXT("evidence_event_ids"),PathEvidence);
            // The producer may select a projected witness path using its ordinary
            // key and operands. Recheck after mechanical execution, then freeze
            // the actual disclosure and presence proof beside the path.
            FGuid WitnessKey;
            if (PathKey.StartsWith(TEXT("trace:"),ESearchCase::CaseSensitive))
            {
                if (!Memory || !MatchProjectedTrace(Store,*Memory,Output,Claim,P.PerspectiveId,Mode,C.WorldTick,Error))
                { if (Error.IsEmpty()) Error=TEXT("The personal lead changed during composition."); return false; }
            }
            else if (PathKey.StartsWith(TEXT("witness:"),ESearchCase::CaseSensitive))
            {
                if (!Memory || !FGuid::Parse(PathKey.Mid(8),WitnessKey)) return false;
                FObject Expected;
                for (const auto& Source:(*Memory)->GetArrayField(TEXT("mysteries")))
                {
                    if (Id(Source->AsObject(),TEXT("claim_ref"))!=Claim ||
                        Source->AsObject()->GetStringField(TEXT("mode"))!=Mode) continue;
                    for (const auto& Entry:Source->AsObject()->GetArrayField(TEXT("paths")))
                    {
                        const auto Offer=Entry->AsObject(); bool Candidate=false;
                        if (!Offer->TryGetBoolField(TEXT("candidate_only"),Candidate) || !Candidate ||
                            Offer->GetStringField(TEXT("key"))!=PathKey || Id(Offer,TEXT("subject_id"))!=Subject ||
                            Offer->GetStringField(TEXT("rule_id"))!=PathRule->RuleId.ToString() ||
                            !Equal(Offer->TryGetField(TEXT("evidence_event_ids")),Output->TryGetField(TEXT("evidence_event_ids")))) continue;
                        Expected=Offer->GetObjectField(TEXT("witness_route"));
                    }
                }
                FObject Current;
                if (!Expected || !WitnessRoute(Store,Claim,Subject,P.PerspectiveId,C.WorldTick,Current,Error) ||
                    !Current || !Equal(MakeShared<FJsonValueObject>(Expected),MakeShared<FJsonValueObject>(Current)))
                { if (Error.IsEmpty()) Error=TEXT("The discovery opportunity changed during composition."); return false; }
                Output->SetObjectField(TEXT("witness_route"),Current);
            }
            Output->SetStringField(TEXT("availability_json"),PathRule->AdmissionJson); Accepted.Add(MakeShared<FJsonValueObject>(Output));
        }
        // No fabricated replacement is created when every route disappears.
        // A later original development can add another evidence-linked mystery
        // record for the same claim without rewriting missed opportunities.
        const auto Entity=Stable(TEXT("noworld:narrative:mystery:")+P.ThreadId.ToString()+TEXT(":")+Key),Receipt=Stable(Entity.ToString()+TEXT(":recorded"));
        auto State=Copy(Item); State->RemoveField(TEXT("evidence_nodes")); State->SetStringField(TEXT("claim_ref"),Claim.ToString());
        State->SetArrayField(TEXT("evidence_event_ids"),EvidenceRows); State->SetArrayField(TEXT("paths"),Accepted);
        State->SetStringField(TEXT("schema"),TEXT("noworld.narrative-mystery.v1")); Provenance(State,Receipt);
        if (!Publish(Entity,TEXT("narrative_mystery"),TEXT("narrative.mystery_constructed"),P.PerspectiveId,State)) return false;
    }
    return true;
}

bool FOGNarrativeAuthorshipService::ReadPresentation(const FOGEntityId& Document,const FOGEntityId& Viewer,
    int64 Tick,FOGAuthoredNarrativePresentation& Out,FString& Error) const
{
    Out={}; FObject State; bool Found=false; int64 Updated=0;
    if (!Viewer.IsValid() || !Read(Store,Document,TEXT("narrative_document"),State,Found,Error,&Updated)) return false;
    if (!Found || Updated>Tick || Id(State,TEXT("viewer_id"))!=Viewer)
    { Error=TEXT("This narrative has not been disclosed to the selected audience."); return false; }
    if (!VerifyDocument(Store,Document,State,Tick,Error)) return false;
    Out.DocumentId=Document; Out.ViewerId=Viewer; Out.ReceiptId=Id(State,TEXT("receipt_id")); Out.LocationId=Id(State,TEXT("location_id"));
    Out.Kind=FName(*State->GetStringField(TEXT("kind"))); Out.Title=State->GetStringField(TEXT("title"));
    State->TryGetBoolField(TEXT("player_only"),Out.bPlayerOnlyPerspective);
    FString Presentation; State->TryGetStringField(TEXT("presentation_definition_id"),Presentation); Out.PresentationDefinitionId=FOGContentId(Presentation);
    auto* Library=UOGDefinitionLibrary::Get();
    for (const auto& Value:State->GetArrayField(TEXT("presentation_sources")))
    {
        const auto Source=Value->AsObject(); FOGDefinitionReference Ref; Ref.System=FName(*Source->GetStringField(TEXT("system")));
        Ref.Id=FOGContentId(Source->GetStringField(TEXT("id"))); auto* Asset=Library?Library->Resolve(Ref.System,Ref.Id):nullptr;
        FString Snapshot; FObject Current,Original;
        if (!SourceSnapshot(Asset,Snapshot,Error) || !Parse(Snapshot,Current,Error) ||
            !Parse(Source->GetStringField(TEXT("snapshot_json")),Original,Error) || !Equal(MakeShared<FJsonValueObject>(Current),MakeShared<FJsonValueObject>(Original)))
        { Error=TEXT("This passage is waiting for its retained presentation source."); return false; }
        Out.SourceReferences.Add(Ref);
    }
    for (const auto& Value:State->GetArrayField(TEXT("lines")))
    {
        const auto Line=Value->AsObject(); FOGAuthoredNarrativeLine View;
        View.LineId=Line->GetStringField(TEXT("key")); View.SpeakerId=Id(Line,TEXT("speaker_id")); View.Text=Line->GetStringField(TEXT("text"));
        FString Media; Line->TryGetStringField(TEXT("presentation_id"),Media); View.PresentationId=FOGContentId(Media);
        const FValues* Choices=nullptr;
        if (Line->TryGetArrayField(TEXT("choices"),Choices))
            for (const auto& ValueChoice:*Choices)
            {
                const auto Choice=ValueChoice->AsObject(); FOGAuthoredNarrativeChoice Item;
                Item.ChoiceId=Choice->GetStringField(TEXT("key")); Item.Text=Choice->GetStringField(TEXT("text")); View.Choices.Add(MoveTemp(Item));
            }
        if (!View.Choices.IsEmpty() && !ReadChoiceSelection(Document,Viewer,View.LineId,Tick,View.SelectedChoiceId,View.ChoiceSelectionReceipt,Error)) return false;
        Out.Lines.Add(MoveTemp(View));
    }
    return true;
}

bool FOGNarrativeAuthorshipService::ListPresentations(const FOGEntityId& Viewer,int64 Tick,TArray<FOGEntityId>& Out,FString& Error) const
{
    Out.Reset();
    if (!Viewer.IsValid() || Tick<0) return false;
    FOGEntityId Cursor;
    TArray<OGNarrativeHistory::FPresentation> Rows;
    do
    {
        TArray<FOGEntityId> Ids; FOGEntityId Next;
        if (!Store.ListEntityIdsByKindPage(TEXT("narrative_document"),Cursor,128,Ids,Next,Error)) return false;
        if (Next.IsValid() && (Ids.IsEmpty() || Next!=Ids.Last() ||
            (Cursor.IsValid() && Next.ToString()<=Cursor.ToString())))
        { Error=TEXT("Discourse recovery lost its ordered continuation."); return false; }
        for (const auto& Entity:Ids)
        {
            bool Found=false; FObject State; int64 Created=0;
            if (!Read(Store,Entity,TEXT("narrative_document"),State,Found,Error,&Created)) return false;
            if (!Found || Created>Tick || Id(State,TEXT("viewer_id"))!=Viewer) continue;
            if (!VerifyDocument(Store,Entity,State,Tick,Error)) return false;
            Rows.Add({Entity,Id(State,TEXT("receipt_id")),Created});
        }
        Cursor=Next;
    } while (Cursor.IsValid());
    if (!OGNarrativeHistory::Chronological(Store,Rows,Error)) return false;
    for (const auto& Row:Rows) Out.Add(Row.Entity);
    return true;
}
