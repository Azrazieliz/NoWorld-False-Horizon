#include "Intelligence/OGIntelligenceService.h"
#include "Intelligence/OGIntelligenceContentAdmissionService.h"
#include "Intelligence/OGIntelligenceContinuityService.h"
#include "Intelligence/OGCombatCandidateEvaluation.h"
#include "Intelligence/OGDispatchCandidateEvaluation.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"
#include "World/OGStrategicOutcomeScope.h"
#include "Dom/JsonObject.h"
#include "IPlatformCrypto.h"
#include "PlatformCryptoTypes.h"
#include "JsonObjectConverter.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
FString Json(const FObject& O)
{ FString Text; FJsonSerializer::Serialize(O.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Parse(const FString& Text,FObject& O,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),O) || !O)
    { if (Error.IsEmpty()) Error=TEXT("Intelligence state is not an unambiguous object."); return false; } return true;
}
// Sorted object keys provide a repeatable content stamp independent of TMap order.
TSharedPtr<FJsonValue> Ordered(const TSharedPtr<FJsonValue>& Value)
{
    if (!Value) return MakeShared<FJsonValueNull>();
    if (Value->Type==EJson::Object)
    {
        auto Result=MakeShared<FJsonObject>(); TArray<FString> Keys;
        Value->AsObject()->Values.GetKeys(Keys); Keys.Sort();
        for (const auto& Key:Keys) Result->SetField(Key,Ordered(Value->AsObject()->Values[Key]));
        return MakeShared<FJsonValueObject>(Result);
    }
    if (Value->Type==EJson::Array)
    { TArray<TSharedPtr<FJsonValue>> Rows; for (const auto& Row:Value->AsArray()) Rows.Add(Ordered(Row)); return MakeShared<FJsonValueArray>(Rows); }
    return Value;
}
FString Canonical(const FObject& O) { return Json(Ordered(MakeShared<FJsonValueObject>(O))->AsObject()); }
bool Hash(const FString& Text,FString& Out,FString& Error)
{
    auto Crypto=IPlatformCrypto::Get().CreateContext();
    if (!Crypto) { Error=TEXT("Canonical intelligence hashing is unavailable."); return false; }
    auto Hasher=Crypto->CreateSHA256Hasher(); FTCHARToUTF8 Bytes(*Text); uint8 Digest[32];
    if (Hasher.Init()!=EPlatformCryptoResult::Success ||
        Hasher.Update(MakeArrayView<const uint8>(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length()))!=EPlatformCryptoResult::Success ||
        Hasher.Finalize(MakeArrayView(Digest))!=EPlatformCryptoResult::Success)
    { Error=TEXT("Canonical intelligence hashing failed."); return false; }
    Out=BytesToHex(Digest,32).ToLower(); return true;
}
FOGEntityId Stable(const FString& Text)
{ FGuid G; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,G); return FOGEntityId(G); }
FOGEntityId Id(const FObject& O,const TCHAR* Key)
{ FString S; FGuid G; return O && O->TryGetStringField(Key,S) && FGuid::Parse(S,G)?FOGEntityId(G):FOGEntityId(); }
bool Read(IOGWorldStore& Store,const FOGEntityId& Id,FName Wanted,FObject& State,FString& Error,bool* Exists=nullptr)
{
    bool Found=false; FName Kind; FString Text; int64 Revision=0;
    if (!Store.TryReadEntity(Id,Found,Kind,Text,Revision,Error)) return false;
    if (Exists) *Exists=Found;
    if (!Found && Exists) { State=MakeShared<FJsonObject>(); return true; }
    if (!Found || Kind!=Wanted) { Error=TEXT("Intelligence work lost its canonical identity."); return false; }
    return Parse(Text,State,Error);
}
bool DefinitionSource(const UOGIntelligenceDefinition& Definition,FString& Snapshot,FString& Fingerprint,FString& Error)
{
    if (!FJsonObjectConverter::UStructToJsonObjectString(Definition.GetClass(),&Definition,Snapshot,0,0))
    { Error=TEXT("The intelligence definition cannot retain its exact source."); return false; }
    FObject O; return Parse(Snapshot,O,Error) && Hash(Canonical(O),Fingerprint,Error);
}
bool Terminal(const FObject& O)
{
    FString State; O->TryGetStringField(TEXT("status"),State);
    return State==TEXT("applied") || State==TEXT("no_action") || State==TEXT("cancelled") || State==TEXT("rejected");
}
bool Keys(const FObject& O,const TSet<FString>& Allowed,FString& Error)
{
    for (const auto& Pair:O->Values) if (!Allowed.Contains(Pair.Key))
    { Error=TEXT("Intelligence proposal contains an unsupported field: ")+Pair.Key; return false; }
    return true;
}
FObject RuleFacts(const FOGWorldEvent& Event,const FObject& Context)
{
    auto Facts=MakeShared<FJsonObject>(); Facts->SetStringField(TEXT("source_event_id"),Event.EventId.ToString());
    Facts->SetStringField(TEXT("source_event_type"),Event.EventType.ToString());
    Facts->SetObjectField(TEXT("perspective"),Context); return Facts;
}
FOGStrategicRuleContext RuleContext(const FOGEntityId& Perspective,const FOGWorldEvent& Event,int64 Tick,const FObject& Context)
{
    FOGStrategicRuleContext C; C.ActorId=C.SubjectId=Perspective; C.WorldTick=Tick;
    C.Bindings.Add(TEXT("actor"),Perspective); C.Bindings.Add(TEXT("cause"),Event.EventId);
    C.Facts=RuleFacts(Event,Context); C.Evidence=MakeShared<FJsonObject>();
    if (Context) C.LocationId=Id(Context,TEXT("location_id")); return C;
}
bool Participant(IOGWorldStore& Store,const FOGEntityId& Id,FName& Kind,FString& Error)
{
    bool Found=false; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Id,Found,Kind,State,Revision,Error)) return false;
    if (!Found) { Error=TEXT("Intelligence cannot bind a nonexistent participant."); return false; } return true;
}
bool ThreadMemory(IOGWorldStore& Store,const FObject& State,int32 Maximum,FObject& Memory,FString& Error)
{
    Memory=MakeShared<FJsonObject>(); auto Prior=Id(State,TEXT("previous_job_id"));
    TArray<TSharedPtr<FJsonValue>> History; TSet<FOGEntityId> Seen;
    while (Prior.IsValid() && History.Num()<Maximum)
    {
        if (Seen.Contains(Prior)) { Error=TEXT("The retained intelligence thread has a cyclic history."); return false; }
        Seen.Add(Prior); FObject PriorState;
        if (!Read(Store,Prior,TEXT("intelligence_job"),PriorState,Error)) return false;
        if (Id(PriorState,TEXT("thread_id"))!=Id(State,TEXT("thread_id")) ||
            Id(PriorState,TEXT("perspective_id"))!=Id(State,TEXT("perspective_id")))
        { Error=TEXT("The retained intelligence history crosses a perspective boundary."); return false; }
        auto Item=MakeShared<FJsonObject>(); Item->SetStringField(TEXT("job_id"),Prior.ToString());
        for (const TCHAR* Key:{TEXT("status"),TEXT("source_event_id"),TEXT("created_tick"),TEXT("settled_tick"),
            TEXT("settlement_receipt_id"),TEXT("failure_reason")})
        { FString Value; if (PriorState->TryGetStringField(Key,Value)) Item->SetStringField(Key,Value); }
        for (const TCHAR* Key:{TEXT("applied_node_receipts"),TEXT("goal_satisfied"),TEXT("deterministic_fallback")})
            if (const auto* Value=PriorState->Values.Find(Key)) Item->SetField(Key,*Value);
        const FObject* Proposal=nullptr;
        if (PriorState->TryGetObjectField(TEXT("accepted_proposal"),Proposal))
        {
            auto Interpretation=MakeShared<FJsonObject>();
            for (const TCHAR* Key:{TEXT("reason"),TEXT("uncertainties"),TEXT("continuity")})
                if (const auto* Value=(*Proposal)->Values.Find(Key)) Interpretation->SetField(Key,*Value);
            Interpretation->SetBoolField(TEXT("canonical_truth"),false);
            Item->SetObjectField(TEXT("prior_interpretation"),Interpretation);
        }
        History.Add(MakeShared<FJsonValueObject>(Item)); Prior=Id(PriorState,TEXT("previous_job_id"));
    }
    Memory->SetArrayField(TEXT("prior_work"),History); Memory->SetBoolField(TEXT("complete"),!Prior.IsValid());
    if (Prior.IsValid()) Memory->SetStringField(TEXT("earlier_job_id"),Prior.ToString());
    return true;
}
void EvaluationFeedback(const FObject& State,const FObject& Context)
{
    const FObject* Feedback=nullptr;
    if (State->TryGetObjectField(TEXT("last_evaluation"),Feedback)) Context->SetObjectField(TEXT("last_evaluation"),*Feedback);
    if (State->TryGetObjectField(TEXT("last_combat_inquiry"),Feedback)) Context->SetObjectField(TEXT("last_combat_inquiry"),*Feedback);
    if (State->TryGetObjectField(TEXT("last_dispatch_inquiry"),Feedback)) Context->SetObjectField(TEXT("last_dispatch_inquiry"),*Feedback);
}
bool RecordInquiryFeedback(IOGWorldStore& Store,const FOGIntelligencePreparedJob& P,
    const FOGAsterionInvocationResult& Result,const FObject& State,const TCHAR* Kind,int64 Count,
    int64 Tick,const FObject& Request,const FObject& Feedback,const TArray<FOGEntityId>& Participants,FString& Error)
{
    const FString Name(Kind);
    Feedback->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-")+Name+TEXT("-feedback.v1"));
    Feedback->SetStringField(TEXT("job_id"),P.JobId.ToString()); Feedback->SetStringField(TEXT("context_stamp"),P.ContextStamp);
    Feedback->SetStringField(TEXT("grounding_stamp"),P.GroundingStamp); Feedback->SetStringField(TEXT("world_tick_exact"),LexToString(Tick));
    Feedback->SetStringField(TEXT("inquiry_index_exact"),LexToString(Count)); Feedback->SetObjectField(TEXT("request"),Request);
    Feedback->SetBoolField(TEXT("gameplay_applied"),false); Feedback->SetBoolField(TEXT("future_prediction"),false);
    Feedback->SetStringField(TEXT("native_capabilities_json"),Result.CapabilitiesJson);
    Feedback->SetStringField(TEXT("native_invocation_json"),Result.ReplyJson);
    Feedback->SetStringField(TEXT("source_revision"),P.Invocation.Source.Revision);
    State->SetObjectField(TEXT("last_")+Name+TEXT("_inquiry"),Feedback);
    State->SetStringField(Name+TEXT("_inquiry_count"),LexToString(Count)); State->SetStringField(TEXT("status"),TEXT("waiting"));
    State->RemoveField(TEXT("failure_reason"));
    FOGWorldEvent Receipt; Receipt.EventId=Stable(P.JobId.ToString()+TEXT(":")+Name+TEXT("-inquiry:")+P.ContextStamp);
    Receipt.EventType=FName(*(TEXT("intelligence.")+Name+TEXT("_inquired"))); Receipt.PrimaryEntity=P.PerspectiveId;
    Receipt.RelatedEntities={P.JobId,P.ThreadId,P.SourceEventId};
    for (const auto& Participant:Participants) Receipt.RelatedEntities.AddUnique(Participant);
    Receipt.WorldTick=Tick; Receipt.PayloadJson=Json(Feedback); Receipt.bChronicleEligible=false;
    return Store.UpsertEntity(P.JobId,TEXT("intelligence_job"),Tick,Json(State),Error) && Store.AppendWorldEvent(Receipt,Error);
}
bool SameClosure(const FObject& Provenance,const FOGDefinitionConsumerLease& Consumer,FString& Error)
{
    const TArray<TSharedPtr<FJsonValue>>* Sources=nullptr; const FObject* Versions=nullptr;
    if (!Provenance || !Provenance->TryGetArrayField(TEXT("definition_sources"),Sources) ||
        !Provenance->TryGetObjectField(TEXT("package_versions"),Versions)) return false;
    TArray<FString> Before,Current=Consumer.GetDefinitionSources();
    for (const auto& Value:*Sources) Before.Add(Value->AsString()); Before.Sort(); Current.Sort();
    if (Before!=Current) { Error=TEXT("Intelligence definition sources no longer match their admitted history."); return false; }
    TArray<FOGContentPackageRecord> Packages; if (!Consumer.DescribeClosure(Packages,Error)) return false;
    if ((*Versions)->Values.Num()!=Packages.Num()) { Error=TEXT("Intelligence dependency closure changed."); return false; }
    for (const auto& Package:Packages)
    {
        const FObject* Old=nullptr; FString Hash; double Version=0;
        if (!(*Versions)->TryGetObjectField(Package.PackageId.ToString(),Old) ||
            !(*Old)->TryGetStringField(TEXT("hash"),Hash) || Hash!=Package.ContentHash ||
            !(*Old)->TryGetNumberField(TEXT("version"),Version) || Version!=Package.Version)
        { Error=TEXT("Intelligence is waiting for its exact historical package closure."); return false; }
    }
    return true;
}
}

bool FOGIntelligenceService::Context(UOGIntelligenceDefinition& D,const FOGEntityId& Perspective,
    const FOGWorldEvent& Event,int64 Tick,FObject& Out,FString& Error,
    TArray<TUniquePtr<FOGDefinitionConsumerLease>>* ContentConsumers) const
{
    Out=MakeShared<FJsonObject>(); bool Found=false; FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Perspective,Found,Kind,State,Revision,Error) || !Found || Kind!=D.PerspectiveEntityKind)
    { if (Error.IsEmpty()) Error=TEXT("The intelligence perspective no longer has its required canonical identity."); return false; }
    FObject Entity; if (!Parse(State,Entity,Error)) return false;
    Out->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-context.v1"));
    Out->SetStringField(TEXT("responsibility"),D.Responsibility.ToString());
    Out->SetStringField(TEXT("perspective_id"),Perspective.ToString());
    Out->SetStringField(TEXT("perspective_kind"),Kind.ToString());
    Out->SetStringField(TEXT("perspective"),D.Perspective==EOGIntelligencePerspective::Individual?TEXT("individual_beliefs"):TEXT("world_author"));
    Out->SetStringField(TEXT("objective"),D.Objective.ToString());
    if (D.bAllowDispatchInquiries)
    {
        auto Inquiry=MakeShared<FJsonObject>(); Inquiry->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-dispatch-inquiry.v1"));
        Inquiry->SetStringField(TEXT("kind"),TEXT("current_owned_command_admission"));
        Inquiry->SetBoolField(TEXT("mission_outcome_prediction"),false);
        Inquiry->SetNumberField(TEXT("maximum_inquiries_per_context"),D.MaximumDispatchInquiriesPerContext);
        Inquiry->SetNumberField(TEXT("maximum_candidates"),D.MaximumDispatchCandidates);
        Inquiry->SetNumberField(TEXT("maximum_participant_selections"),D.MaximumDispatchParticipantSelections);
        Inquiry->SetNumberField(TEXT("maximum_evidence_bytes"),D.MaximumDispatchEvidenceBytes);
        Out->SetObjectField(TEXT("dispatch_inquiry_contract"),Inquiry);
    }
    if (!D.CombatModelFactKeys.IsEmpty())
    {
        auto Inquiry=MakeShared<FJsonObject>(); Inquiry->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-combat-inquiry.v1"));
        Inquiry->SetStringField(TEXT("model_requirement"),TEXT("exact_current_complete_canonical_perspective_belief"));
        Inquiry->SetStringField(TEXT("outcome_kind"),TEXT("conditional_declarative_turn_execution"));
        Inquiry->SetBoolField(TEXT("world_or_native_authority_forecast"),false);
        TArray<TSharedPtr<FJsonValue>> Keys; for (const FName Key:D.CombatModelFactKeys) Keys.Add(MakeShared<FJsonValueString>(Key.ToString()));
        Inquiry->SetArrayField(TEXT("model_fact_keys"),Keys);
        Inquiry->SetNumberField(TEXT("maximum_inquiries_per_context"),D.MaximumCombatInquiriesPerContext);
        Inquiry->SetNumberField(TEXT("maximum_scenarios"),D.MaximumCombatScenarios);
        Inquiry->SetNumberField(TEXT("maximum_actions"),D.MaximumCombatActions);
        Inquiry->SetNumberField(TEXT("maximum_model_bytes"),D.MaximumCombatModelBytes);
        Inquiry->SetStringField(TEXT("maximum_expansion_units_exact"),LexToString(D.MaximumCombatExpansionUnits));
        Inquiry->SetNumberField(TEXT("maximum_outcome_bytes"),D.MaximumCombatOutcomeBytes);
        Inquiry->SetNumberField(TEXT("maximum_log_events"),D.MaximumCombatLogEvents);
        Out->SetObjectField(TEXT("combat_inquiry_contract"),Inquiry);
    }
    auto Own=MakeShared<FJsonObject>(); TArray<FName> Fields=D.OwnStateFields;
    Fields.Sort([](FName A,FName B){return A.LexicalLess(B);});
    for (FName Field:Fields) if (const auto* Value=Entity->Values.Find(Field.ToString())) Own->SetField(Field.ToString(),*Value);
    Out->SetObjectField(TEXT("own_state"),Own);
    FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Perspective,Found,Presence,Error)) return false;
    if (Found)
    {
        if (Presence.UpdatedWorldTick>Tick) { Error=TEXT("Intelligence cannot inspect a future presence state."); return false; }
        Out->SetStringField(TEXT("location_id"),Presence.LocationId.ToString());
        Out->SetStringField(TEXT("presence_tick"),LexToString(Presence.UpdatedWorldTick));
        Out->SetStringField(TEXT("movement_context"),Presence.MovementContext.ToString());
    }
    TArray<FOGKnowledgeFactRecord> Facts;
    if (!Store.ListKnowledgeFactsByOwner(Perspective,Facts,Error)) return false;
    Facts.Sort([](const auto& A,const auto& B)
    { const FString AK=A.FactKey.ToString()+A.SubjectEntityId.ToString(),BK=B.FactKey.ToString()+B.SubjectEntityId.ToString(); return AK<BK; });
    bool SourceKnown=Event.PrimaryEntity==Perspective || D.Perspective==EOGIntelligencePerspective::WorldAuthor;
    TArray<TSharedPtr<FJsonValue>> Known; TSet<FOGEntityId> Participants,OwnedManifestations; Participants.Add(Perspective);
    if (D.bIncludeOwnedDispatchContext)
    {
        FObject Orders,Roster;
        if (!FOGDispatchCandidateEvaluation::ProjectOwnedOrders(Store,Perspective,Tick,D.MaximumOwnedDispatchContext,Orders,Error) ||
            !FOGDispatchCandidateEvaluation::ProjectOwnedParticipants(Store,Perspective,Tick,D.MaximumOwnedDispatchParticipants,Roster,Error)) return false;
        Out->SetObjectField(TEXT("owned_dispatches"),Orders);
        Out->SetObjectField(TEXT("owned_dispatch_roster"),Roster);
        for (const auto& Row:Roster->GetArrayField(TEXT("manifestations")))
        {
            const auto Copy=Id(Row->AsObject(),TEXT("manifestation_id"));
            if (Copy.IsValid()) { OwnedManifestations.Add(Copy); Participants.Add(Copy); }
        }
        // The issuing Ruler already owns these actual commands. This explicit
        // scope adds their participants/targets, never somebody else's roster.
        for (const auto& Row:Orders->GetArrayField(TEXT("orders")))
        {
            const auto Order=Row->AsObject(); const auto OrderId=Id(Order,TEXT("dispatch_id")),Target=Id(Order,TEXT("target_id"));
            if (OrderId.IsValid()) Participants.Add(OrderId); if (Target.IsValid()) Participants.Add(Target);
            for (const auto& Value:Order->GetArrayField(TEXT("participant_ids")))
            { FGuid Guid; if (FGuid::Parse(Value->AsString(),Guid) && Guid.IsValid()) Participants.Add(FOGEntityId(Guid)); }
        }
    }
    bool Truncated=false;
    for (const auto& Fact:Facts)
    {
        if (Fact.UpdatedWorldTick>Tick || Fact.LearnedWorldTick>Tick || Fact.OwnerEntityId!=Perspective) continue;
        if (Fact.SourceEventId==Event.EventId) SourceKnown=true;
        if (!D.ContextFactKeys.Contains(Fact.FactKey)) continue;
        if (Known.Num()>=D.MaximumContextFacts) { Truncated=true; continue; }
        auto F=MakeShared<FJsonObject>(); F->SetStringField(TEXT("key"),Fact.FactKey.ToString());
        F->SetStringField(TEXT("subject"),Fact.SubjectEntityId.ToString()); F->SetStringField(TEXT("value_json"),Fact.ValueJson);
        F->SetStringField(TEXT("belief"),Fact.BeliefState.ToString()); F->SetNumberField(TEXT("confidence_bps"),Fact.ConfidenceBps);
        F->SetStringField(TEXT("source_event"),Fact.SourceEventId.ToString()); F->SetStringField(TEXT("source_entity"),Fact.SourceEntityId.ToString());
        F->SetStringField(TEXT("learned_tick"),LexToString(Fact.LearnedWorldTick)); F->SetStringField(TEXT("updated_tick"),LexToString(Fact.UpdatedWorldTick));
        if (Fact.bHasEvidenceWorldTick) F->SetStringField(TEXT("evidence_tick"),LexToString(Fact.EvidenceWorldTick));
        Known.Add(MakeShared<FJsonValueObject>(F)); if (Fact.SubjectEntityId.IsValid()) Participants.Add(Fact.SubjectEntityId);
    }
    if (!SourceKnown) { Error=TEXT("The individual has no actual perspective evidence for this cause."); return false; }
    Out->SetArrayField(TEXT("knowledge"),Known); Out->SetBoolField(TEXT("context_complete"),!Truncated);
    auto Cause=MakeShared<FJsonObject>(); Cause->SetStringField(TEXT("event_id"),Event.EventId.ToString());
    Cause->SetStringField(TEXT("event_type"),Event.EventType.ToString()); Cause->SetStringField(TEXT("world_tick"),LexToString(Event.WorldTick));
    if (D.Perspective==EOGIntelligencePerspective::WorldAuthor)
    {
        Cause->SetStringField(TEXT("canonical_payload_json"),Event.PayloadJson);
        if (Event.PrimaryEntity.IsValid()) Participants.Add(Event.PrimaryEntity);
        for (const auto& Id:Event.RelatedEntities) if (Id.IsValid()) Participants.Add(Id);
    }
    // An observed event is not blanket permission to read every related entity.
    Out->SetObjectField(TEXT("cause"),Cause);
    TArray<TSharedPtr<FJsonValue>> WorldContext;
    bool WorldComplete=true;
    for (const auto& Scope:D.WorldContextScopes)
    {
        // Definition admission enforces the same boundary. Keep this check at
        // execution too, so no mutable asset can confer global AI knowledge.
        if (D.Perspective!=EOGIntelligencePerspective::WorldAuthor)
        { Error=TEXT("An individual cannot inspect an author's hidden World context."); return false; }
        TArray<FOGEntityId> Ids;
        if (!Store.ListEntityIdsByKind(Scope.EntityKind,Ids,Error)) return false;
        Ids.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
        int32 Examined=0,Included=0;
        for (const auto& Candidate:Ids)
        {
            if (Examined>=Scope.MaximumExamined || Included>=Scope.MaximumResults) { WorldComplete=false; break; }
            ++Examined;
            auto C=RuleContext(Perspective,Event,Tick,Out); C.PackageHost=Host;
            C.SubjectId=C.TargetId=Candidate; C.Bindings.Add(TEXT("subject"),Candidate); C.Bindings.Add(TEXT("target"),Candidate);
            bool Relevant=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Scope.RequirementsJson,C,Relevant,Error)) return false;
            if (!Relevant) continue;
            bool Exists=false; FName Type; FString Text; int64 Updated=0;
            if (!Store.TryReadEntity(Candidate,Exists,Type,Text,Updated,Error)) return false;
            if (!Exists || Type!=Scope.EntityKind || Updated>Tick) continue;
            FObject Actual; if (!Parse(Text,Actual,Error)) return false;
            auto Item=MakeShared<FJsonObject>(); Item->SetStringField(TEXT("scope"),Scope.ScopeId.ToString());
            Item->SetStringField(TEXT("entity_id"),Candidate.ToString()); Item->SetStringField(TEXT("entity_kind"),Type.ToString());
            Item->SetStringField(TEXT("updated_tick"),LexToString(Updated));
            auto Projection=MakeShared<FJsonObject>();
            for (FName Field:Scope.Fields) if (const auto* Value=Actual->Values.Find(Field.ToString())) Projection->SetField(Field.ToString(),*Value);
            Item->SetObjectField(TEXT("state"),Projection); WorldContext.Add(MakeShared<FJsonValueObject>(Item));
            Participants.Add(Candidate); ++Included;
        }
    }
    Out->SetArrayField(TEXT("world_context"),WorldContext); Out->SetBoolField(TEXT("world_context_complete"),WorldComplete);
    TArray<FOGEntityId> OrderedParticipants=Participants.Array();
    OrderedParticipants.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    TArray<TSharedPtr<FJsonValue>> People;
    for (const auto& Id:OrderedParticipants)
    {
        bool Exists=false; FName Type; FString Ignored; int64 Rev=0;
        if (!Store.TryReadEntity(Id,Exists,Type,Ignored,Rev,Error)) return false;
        if (!Exists) continue;
        auto P=MakeShared<FJsonObject>(); P->SetStringField(TEXT("id"),Id.ToString()); P->SetStringField(TEXT("kind"),Type.ToString());
        People.Add(MakeShared<FJsonValueObject>(P));
    }
    Out->SetArrayField(TEXT("participants"),People);
    TArray<TSharedPtr<FJsonValue>> Content; bool ContentComplete=true;
    FOGIntelligenceContentAdmissionService Admission(Store,Host);
    if (!Admission.Project(Perspective,D.Perspective==EOGIntelligencePerspective::WorldAuthor,D.ContextContentSystems,
        Tick,D.MaximumContextContent,Content,ContentComplete,Error,ContentConsumers)) return false;
    Out->SetArrayField(TEXT("installed_content"),Content);
    Out->SetBoolField(TEXT("content_context_complete"),ContentComplete);
    TArray<TSharedPtr<FJsonValue>> Operations;
    for (const auto& Op:D.Operators)
    {
        auto O=MakeShared<FJsonObject>(); O->SetStringField(TEXT("id"),Op.OperatorId.ToString());
        O->SetStringField(TEXT("meaning"),Op.Meaning.ToString()); O->SetBoolField(TEXT("repeatable"),Op.bRepeatable);
        TArray<TSharedPtr<FJsonValue>> Slots;
        for (const auto& Slot:Op.Slots)
        {
            auto S=MakeShared<FJsonObject>(); S->SetStringField(TEXT("name"),Slot.Name.ToString()); S->SetStringField(TEXT("kind"),Slot.EntityKind.ToString());
            TArray<TSharedPtr<FJsonValue>> Eligible;
            for (const auto& Person:People)
            {
                const auto P=Person->AsObject(); const auto Candidate=Id(P,TEXT("id"));
                if (P->GetStringField(TEXT("kind"))!=Slot.EntityKind.ToString()) continue;
                const bool Self=Candidate==Perspective && Slot.bAllowPerspective;
                bool KnownSlot=Slot.KnowledgeFactKeys.IsEmpty() && D.Perspective==EOGIntelligencePerspective::WorldAuthor;
                for (const auto& F:Known) if (F->AsObject()->GetStringField(TEXT("subject"))==Candidate.ToString() &&
                    Slot.KnowledgeFactKeys.Contains(FName(*F->AsObject()->GetStringField(TEXT("key"))))) KnownSlot=true;
                if (Self || KnownSlot || (Slot.bAllowOwnedManifestation && OwnedManifestations.Contains(Candidate)))
                    Eligible.Add(MakeShared<FJsonValueString>(Candidate.ToString()));
            }
            S->SetArrayField(TEXT("candidates"),Eligible); Slots.Add(MakeShared<FJsonValueObject>(S));
        }
        O->SetArrayField(TEXT("slots"),Slots);
        TArray<TSharedPtr<FJsonValue>> ContentSlots;
        for (const auto& Slot:Op.ContentSlots)
        {
            auto S=MakeShared<FJsonObject>(); S->SetStringField(TEXT("name"),Slot.Name.ToString());
            S->SetStringField(TEXT("definition_system"),Slot.DefinitionSystem.ToString());
            S->SetBoolField(TEXT("prospective_introduction"),Slot.bProspectiveIntroduction);
            TArray<TSharedPtr<FJsonValue>> Candidates;
            for (const auto& Value:Content)
            {
                const auto Item=Value->AsObject();
                if (Item->GetStringField(TEXT("definition_system"))!=Slot.DefinitionSystem.ToString() ||
                    (Slot.bFromCausalAdmissionOnly && Item->GetStringField(TEXT("availability_receipt_id"))!=Event.EventId.ToString())) continue;
                bool Matches=true;
                for (FName Tag:Slot.RequiredSemanticTags)
                    if (!Item->GetArrayField(TEXT("semantic_tags")).ContainsByPredicate([&](const auto& T){return T->AsString()==Tag.ToString();})) Matches=false;
                if (Matches) Candidates.Add(MakeShared<FJsonValueString>(Item->GetStringField(TEXT("admission_id"))));
            }
            S->SetArrayField(TEXT("candidates"),Candidates); ContentSlots.Add(MakeShared<FJsonValueObject>(S));
        }
        O->SetArrayField(TEXT("content_slots"),ContentSlots); Operations.Add(MakeShared<FJsonValueObject>(O));
    }
    Out->SetArrayField(TEXT("operators"),Operations); return true;
}

bool FOGIntelligenceService::Observe(UOGIntelligenceDefinition& D,const FOGWorldEvent& Event,
    const FOGEntityId& Perspective,int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive()) { Error=TEXT("Intelligence observation requires canonical transaction ownership."); return false; }
    const auto Job=Stable(TEXT("noworld:intelligence:job:")+D.DefinitionId.ToString()+TEXT(":")+Perspective.ToString()+TEXT(":")+Event.EventId.ToString());
    bool Found=false; FObject State;
    if (!Read(Store,Job,TEXT("intelligence_job"),State,Error,&Found)) return false;
    if (Found) return true;
    FObject SourcePayload;
    if (Parse(Event.PayloadJson,SourcePayload,Error))
    {
        FString Producer;
        if (SourcePayload->TryGetStringField(TEXT("intelligence_definition_id"),Producer) && Producer==D.DefinitionId.ToString()) return true;
    }
    else Error.Reset(); // A causal event may legitimately have a non-object payload.
    FObject Snapshot; FString ContextError;
    if (!Context(D,Perspective,Event,Tick,Snapshot,ContextError))
    {
        if (ContextError==TEXT("The intelligence perspective no longer has its required canonical identity.") ||
            ContextError==TEXT("The individual has no actual perspective evidence for this cause.")) return true;
        Error=ContextError; return false;
    }
    auto C=RuleContext(Perspective,Event,Tick,Snapshot); C.PackageHost=Host;
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,D.EligibilityJson,C,Eligible,Error)) return false;
    if (!Eligible) return true;
    FString Source,Fingerprint;
    if (!DefinitionSource(D,Source,Fingerprint,Error)) return false;
    FObject Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,D,Host,Provenance,Error)) return false;
    const auto Thread=Stable(TEXT("noworld:intelligence:thread:")+D.DefinitionId.ToString()+TEXT(":")+Perspective.ToString());
    FObject ThreadState; bool HasThread=false;
    if (!Read(Store,Thread,TEXT("intelligence_thread"),ThreadState,Error,&HasThread)) return false;
    State->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-job.v1"));
    State->SetStringField(TEXT("definition_id"),D.DefinitionId.ToString());
    State->SetStringField(TEXT("definition_fingerprint"),Fingerprint); State->SetStringField(TEXT("definition_snapshot"),Source);
    State->SetObjectField(TEXT("definition_provenance"),Provenance);
    State->SetStringField(TEXT("perspective_id"),Perspective.ToString()); State->SetStringField(TEXT("source_event_id"),Event.EventId.ToString());
    State->SetStringField(TEXT("thread_id"),Thread.ToString()); State->SetStringField(TEXT("created_tick"),LexToString(Tick));
    State->SetStringField(TEXT("status"),TEXT("pending")); State->SetStringField(TEXT("attempt"),TEXT("0"));
    if (HasThread) State->SetStringField(TEXT("previous_job_id"),Id(ThreadState,TEXT("last_job_id")).ToString());
    ThreadState->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-thread.v1"));
    ThreadState->SetStringField(TEXT("definition_id"),D.DefinitionId.ToString()); ThreadState->SetStringField(TEXT("perspective_id"),Perspective.ToString());
    ThreadState->SetStringField(TEXT("last_job_id"),Job.ToString()); ThreadState->SetStringField(TEXT("status"),TEXT("open"));
    ThreadState->SetStringField(TEXT("last_cause_event_id"),Event.EventId.ToString());
    FOGWorldEvent Receipt; Receipt.EventId=Stable(Job.ToString()+TEXT(":observed")); Receipt.EventType=TEXT("intelligence.work_requested");
    Receipt.PrimaryEntity=Perspective; Receipt.RelatedEntities={Job,Thread,Event.EventId}; Receipt.WorldTick=Tick;
    Receipt.PayloadJson=Json(State);
    return Store.UpsertEntity(Job,TEXT("intelligence_job"),Tick,Json(State),Error) &&
        Store.UpsertEntity(Thread,TEXT("intelligence_thread"),Tick,Json(ThreadState),Error) && Store.AppendWorldEvent(Receipt,Error);
}

bool FOGIntelligenceService::Ingest(int64 Tick,int32 MaximumEvents,FString& Error,bool* bMore)
{
    if (bMore) *bMore=false;
    if (!Store.IsWriteTransactionActive() || Tick<0 || MaximumEvents<=0)
    { Error=TEXT("Intelligence ingestion needs a canonical transaction and a positive work allowance."); return false; }
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return true;
    TArray<UDataAsset*> Assets; Library->List(UOGIntelligenceDefinition::DefinitionSystem(),UOGIntelligenceDefinition::StaticClass(),Assets);
    Assets.Sort([](const UDataAsset& A,const UDataAsset& B){return A.GetPathName()<B.GetPathName();});
    const auto CursorId=Stable(TEXT("noworld:intelligence:receipt_cursor:v1")); FObject Cursor; bool Found=false;
    if (!Read(Store,CursorId,TEXT("canonical_receipt_cursor"),Cursor,Error,&Found)) return false;
    TArray<FOGWorldEvent> Events;
    if (!Store.ListWorldEventsAfterEvent(Id(Cursor,TEXT("after_event_id")),MaximumEvents,Events,Error)) return false;
    if (bMore) *bMore=Events.Num()==MaximumEvents;
    if (Events.IsEmpty()) return true;
    for (const auto& Event:Events)
    {
        if (Event.WorldTick>Tick) break;
        for (UDataAsset* Asset:Assets)
        {
            auto* Definition=Cast<UOGIntelligenceDefinition>(Asset);
            if (!Definition || !Definition->ObservedEventTypes.Contains(Event.EventType)) continue;
            if (!Definition->ValidateDefinition(Error)) return false;
            TArray<FOGEntityId> Perspectives=Definition->PerspectiveEntities;
            if (Perspectives.IsEmpty() && Event.PrimaryEntity.IsValid()) Perspectives.Add(Event.PrimaryEntity);
            for (const auto& Perspective:Perspectives) if (!Observe(*Definition,Event,Perspective,Tick,Error)) return false;
        }
        Cursor->SetStringField(TEXT("after_event_id"),Event.EventId.ToString());
    }
    Cursor->SetStringField(TEXT("consumer"),TEXT("game.intelligence.v1"));
    return Store.UpsertEntity(CursorId,TEXT("canonical_receipt_cursor"),Tick,Json(Cursor),Error);
}

bool FOGIntelligenceService::ListPending(TArray<FOGEntityId>& Out,FString& Error) const
{
    Out.Reset(); TArray<FOGEntityId> Ids;
    if (!Store.ListEntityIdsByKind(TEXT("intelligence_job"),Ids,Error)) return false;
    Ids.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Job:Ids)
    {
        FObject State; if (!Read(Store,Job,TEXT("intelligence_job"),State,Error)) return false;
        if (!Terminal(State)) Out.Add(Job);
    }
    return true;
}

bool FOGIntelligenceService::Prepare(const FOGEntityId& Job,int64 Tick,int64 ProcessMemoryBytes,
    FOGIntelligencePreparedJob& Out,FString& Error)
{
    Out={}; FObject State;
    if (!Read(Store,Job,TEXT("intelligence_job"),State,Error) || Terminal(State)) return false;
    auto* Library=UOGDefinitionLibrary::Get(); FString DefinitionId,Expected;
    if (!State->TryGetStringField(TEXT("definition_id"),DefinitionId) || !State->TryGetStringField(TEXT("definition_fingerprint"),Expected)) return false;
    auto* Definition=Library?Cast<UOGIntelligenceDefinition>(Library->Resolve(UOGIntelligenceDefinition::DefinitionSystem(),FOGContentId(DefinitionId))):nullptr;
    FString Source,Actual;
    if (!Definition || !Definition->ValidateDefinition(Error) || !DefinitionSource(*Definition,Source,Actual,Error) || Actual!=Expected)
    { if (Error.IsEmpty()) Error=TEXT("The intelligence job is waiting for its exact historical definition revision."); return false; }
    Out.Consumer=Library->AcquireConsumer(UOGIntelligenceDefinition::DefinitionSystem(),Definition->DefinitionId,Definition,Host,Error);
    if (!Out.Consumer) return false;
    const FObject* Historical=nullptr;
    if (!State->TryGetObjectField(TEXT("definition_provenance"),Historical) || !SameClosure(*Historical,*Out.Consumer,Error)) return false;
    Out.JobId=Job; Out.PerspectiveId=Id(State,TEXT("perspective_id")); Out.SourceEventId=Id(State,TEXT("source_event_id"));
    Out.ThreadId=Id(State,TEXT("thread_id")); Out.Definition.Reset(Definition); Out.DefinitionFingerprint=Expected;
    bool Found=false; FOGWorldEvent Cause;
    if (!Store.TryReadWorldEvent(Out.SourceEventId,Found,Cause,Error) || !Found || Cause.WorldTick>Tick) return false;
    FObject Snapshot;
    if (!Context(*Definition,Out.PerspectiveId,Cause,Tick,Snapshot,Error,&Out.ContentConsumers)) return false;
    FObject Thread; if (!Read(Store,Out.ThreadId,TEXT("intelligence_thread"),Thread,Error)) return false;
    // Retained thread memory records actual previous plan receipts, not invented history.
    FObject Memory; if (!ThreadMemory(Store,State,Definition->MaximumMemoryJobs,Memory,Error)) return false;
    Snapshot->SetObjectField(TEXT("thread_memory"),Memory);
    auto MemoryContext=RuleContext(Out.PerspectiveId,Cause,Tick,Snapshot); MemoryContext.PackageHost=Host;
    FOGIntelligenceContinuityService Continuity(Store); FObject Notes;
    if (!Continuity.Project(*Definition,Out.DefinitionFingerprint,Out.ThreadId,MemoryContext,Notes,Error)) return false;
    Snapshot->SetObjectField(TEXT("continuity_memory"),Notes);
    if (!Hash(Canonical(Snapshot),Out.GroundingStamp,Error)) return false;
    EvaluationFeedback(State,Snapshot);
    if (!Hash(Canonical(Snapshot),Out.ContextStamp,Error)) return false;
    Snapshot->SetStringField(TEXT("context_stamp"),Out.ContextStamp); Snapshot->SetStringField(TEXT("job_id"),Job.ToString());
    Out.ContextJson=Canonical(Snapshot);
    auto& Invocation=Out.Invocation; Invocation.ProcessMemoryBytes=ProcessMemoryBytes;
    Invocation.InputsJson=Out.ContextJson; Invocation.Operation=Definition->ExportedOperation;
    Invocation.TrustedKeysJson=Definition->TrustedKeysJson; Invocation.Seed=Out.ContextStamp;
    for (const auto& Query:Definition->KnowledgeQueries)
    { FOGAsterionKnowledgeQuery Native; Native.Key=Query.Key.ToString(); Native.RequestJson=Query.RequestJson;
        Native.MaximumPages=Query.MaximumPages; Invocation.KnowledgeQueries.Add(MoveTemp(Native)); }
    Invocation.Grant.Work=Definition->ExecutionWork; Invocation.Grant.ReadBytes=Definition->ExecutionReadBytes;
    Invocation.Grant.OutputBytes=Definition->ExecutionOutputBytes; Invocation.Grant.MemoryBytes=Definition->ExecutionMemoryBytes;
    Invocation.Grant.Depth=Definition->ExecutionDepth; Invocation.Grant.Branches=Definition->ExecutionBranches;
    auto Bind=[&](const FOGIntelligenceSource& Input,FOGAsterionPinnedSource& Target)
    {
        Target.Namespace=Input.Namespace; Target.Revision=Input.Revision; Target.Sha256=Input.Sha256;
        Target.Path=FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectContentDir(),Input.ContentRelativePath));
        return Out.Consumer->ValidateContentFile(Target.Path,true,Error);
    };
    if (!Definition->ExportedOperation.IsEmpty() && FOGAsterionNativeHost::IsBundled())
    {
        if (!Bind(Definition->AsterionSource,Invocation.Source)) return false;
        for (const auto& Input:Definition->KnowledgeSources)
        { FOGAsterionPinnedSource Target; if (!Bind(Input,Target)) return false; Invocation.Dependencies.Add(Target); }
    }
    return true;
}

bool FOGIntelligenceService::RecordPrepared(const FOGIntelligencePreparedJob& P,int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive()) { Error=TEXT("Prepared intelligence work must be committed with canonical transaction ownership."); return false; }
    FObject State; if (!Read(Store,P.JobId,TEXT("intelligence_job"),State,Error) || Terminal(State)) return false;
    FString Previous; State->TryGetStringField(TEXT("context_stamp"),Previous);
    FString PreviousGrounding; State->TryGetStringField(TEXT("grounding_stamp"),PreviousGrounding);
    if (PreviousGrounding!=P.GroundingStamp)
    { State->SetStringField(TEXT("replan_count"),TEXT("0")); State->SetStringField(TEXT("combat_inquiry_count"),TEXT("0"));
        State->SetStringField(TEXT("dispatch_inquiry_count"),TEXT("0")); }
    State->SetStringField(TEXT("grounding_stamp"),P.GroundingStamp);
    State->SetStringField(TEXT("context_stamp"),P.ContextStamp); State->SetStringField(TEXT("context_json"),P.ContextJson);
    State->SetStringField(TEXT("status"),TEXT("running")); State->RemoveField(TEXT("failure_reason"));
    State->SetStringField(TEXT("prepared_tick"),LexToString(Tick));
    if (Previous!=P.ContextStamp)
    {
        int64 Attempt=0; FString Text; State->TryGetStringField(TEXT("attempt"),Text);
        if (!LexTryParseString(Attempt,*Text) || Attempt<0 || Attempt==MAX_int64)
        { Error=TEXT("Intelligence attempt history is invalid."); return false; }
        State->SetStringField(TEXT("attempt"),LexToString(Attempt+1));
    }
    return Store.UpsertEntity(P.JobId,TEXT("intelligence_job"),Tick,Json(State),Error);
}

namespace
{
struct FPlanNode
{
    FString Id;
    const FOGIntelligenceGameplayOperator* Operator=nullptr;
    TMap<FName,FOGEntityId> Bindings;
    TMap<FName,FOGEntityId> ContentBindings;
    TArray<FString> After;
};
bool Token(const FString& Text)
{
    if (Text.IsEmpty() || Text.Len()>128) return false;
    for (TCHAR C:Text) if (!FChar::IsAlnum(C) && C!='_' && C!='-' && C!='.') return false;
    return true;
}
bool Plan(const FObject& Proposal,const UOGIntelligenceDefinition& D,const FObject& Context,
    TArray<FPlanNode>& OrderedPlan,FString& Error)
{
    OrderedPlan.Reset();
    if (!Keys(Proposal,{TEXT("schema"),TEXT("job_id"),TEXT("context_stamp"),TEXT("nodes"),TEXT("reason"),TEXT("uncertainties"),TEXT("continuity")},Error)) return false;
    FString Schema;
    if (!Proposal->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.intelligence-proposal.v1"))
    { Error=TEXT("The intelligence result does not implement the installed NoWorld proposal contract."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Proposal->TryGetArrayField(TEXT("nodes"),Rows) || Rows->Num()>D.MaximumPlanNodes)
    { Error=TEXT("The proposed plan exceeds its admitted execution envelope."); return false; }
    TMap<FString,FPlanNode> Nodes; TSet<FName> UsedOperators;
    const auto& Available=Context->GetArrayField(TEXT("operators"));
    for (const auto& Value:*Rows)
    {
        if (!Value || Value->Type!=EJson::Object) return false;
        const auto Row=Value->AsObject(); FPlanNode Node; FString Op;
        if (!Keys(Row,{TEXT("id"),TEXT("operator"),TEXT("bindings"),TEXT("content_bindings"),TEXT("after")},Error) ||
            !Row->TryGetStringField(TEXT("id"),Node.Id) || !Token(Node.Id) || Nodes.Contains(Node.Id) ||
            !Row->TryGetStringField(TEXT("operator"),Op))
        { if (Error.IsEmpty()) Error=TEXT("The proposed plan has an invalid or repeated node identity."); return false; }
        Node.Operator=D.Operators.FindByPredicate([&](const auto& O){return O.OperatorId==FName(*Op);});
        if (!Node.Operator || (!Node.Operator->bRepeatable && UsedOperators.Contains(Node.Operator->OperatorId)))
        { Error=TEXT("The proposed operation is unsupported or repeated without authored authority."); return false; }
        UsedOperators.Add(Node.Operator->OperatorId);
        const FObject* Bindings=nullptr;
        if (!Row->TryGetObjectField(TEXT("bindings"),Bindings) || (*Bindings)->Values.Num()!=Node.Operator->Slots.Num())
        { Error=TEXT("The proposed operation does not bind exactly its declared participant roles."); return false; }
        const auto* Operation=Available.FindByPredicate([&](const auto& O){return O->AsObject()->GetStringField(TEXT("id"))==Op;});
        if (!Operation) return false;
        for (const auto& Slot:Node.Operator->Slots)
        {
            FString Selected;
            if (!(*Bindings)->TryGetStringField(Slot.Name.ToString(),Selected)) return false;
            const auto& Slots=(*Operation)->AsObject()->GetArrayField(TEXT("slots"));
            const auto* Allowed=Slots.FindByPredicate([&](const auto& S){return S->AsObject()->GetStringField(TEXT("name"))==Slot.Name.ToString();});
            if (!Allowed || !(*Allowed)->AsObject()->GetArrayField(TEXT("candidates")).ContainsByPredicate([&](const auto& C){return C->AsString()==Selected;}))
            { Error=TEXT("The proposal attempted to select a participant outside its actual knowledge and role contract."); return false; }
            FGuid Guid; if (!FGuid::Parse(Selected,Guid) || !Guid.IsValid()) return false;
            Node.Bindings.Add(Slot.Name,FOGEntityId(Guid));
        }
        const FObject* ContentBindings=nullptr;
        const bool HasContentBindings=Row->TryGetObjectField(TEXT("content_bindings"),ContentBindings);
        if ((!HasContentBindings && !Node.Operator->ContentSlots.IsEmpty()) ||
            (HasContentBindings && (*ContentBindings)->Values.Num()!=Node.Operator->ContentSlots.Num()))
        { Error=TEXT("The proposed operation must select exactly its declared installed content roles."); return false; }
        for (const auto& Slot:Node.Operator->ContentSlots)
        {
            FString Selected;
            if (!(*ContentBindings)->TryGetStringField(Slot.Name.ToString(),Selected)) return false;
            const auto& Slots=(*Operation)->AsObject()->GetArrayField(TEXT("content_slots"));
            const auto* Allowed=Slots.FindByPredicate([&](const auto& S){return S->AsObject()->GetStringField(TEXT("name"))==Slot.Name.ToString();});
            if (!Allowed || !(*Allowed)->AsObject()->GetArrayField(TEXT("candidates")).ContainsByPredicate([&](const auto& C){return C->AsString()==Selected;}))
            { Error=TEXT("The proposal selected content outside its actual semantic admission and perspective."); return false; }
            FGuid Guid; if (!FGuid::Parse(Selected,Guid) || !Guid.IsValid()) return false;
            Node.ContentBindings.Add(Slot.Name,FOGEntityId(Guid));
        }
        const TArray<TSharedPtr<FJsonValue>>* Predecessors=nullptr;
        if (!Row->TryGetArrayField(TEXT("after"),Predecessors)) return false;
        for (const auto& V:*Predecessors)
        {
            FString Id;
            if (!V || !V->TryGetString(Id) || !Token(Id) || Node.After.Contains(Id) || Id==Node.Id)
            { Error=TEXT("A proposed causal dependency is invalid."); return false; }
            Node.After.Add(Id);
        }
        Nodes.Add(Node.Id,MoveTemp(Node));
    }
    TSet<FString> Done;
    while (Done.Num()<Nodes.Num())
    {
        TArray<FString> Ready;
        for (const auto& Pair:Nodes)
        {
            if (Done.Contains(Pair.Key)) continue;
            bool Complete=true;
            for (const auto& Before:Pair.Value.After)
            {
                if (!Nodes.Contains(Before)) { Error=TEXT("The proposed plan references an absent causal predecessor."); return false; }
                if (!Done.Contains(Before)) Complete=false;
            }
            if (Complete) Ready.Add(Pair.Key);
        }
        if (Ready.IsEmpty()) { Error=TEXT("The proposed causal plan contains a cycle."); return false; }
        Ready.Sort(); for (const auto& Name:Ready) { OrderedPlan.Add(Nodes[Name]); Done.Add(Name); }
    }
    return true;
}
FObject Fallback(const FOGIntelligencePreparedJob& P)
{
    auto Result=MakeShared<FJsonObject>(); Result->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-proposal.v1"));
    Result->SetStringField(TEXT("job_id"),P.JobId.ToString()); Result->SetStringField(TEXT("context_stamp"),P.ContextStamp);
    Result->SetStringField(TEXT("reason"),TEXT("Explicit installed deterministic fallback; no advanced intelligence competence asserted."));
    TArray<TSharedPtr<FJsonValue>> Nodes;
    for (int32 I=0;I<P.Definition->DeterministicFallback.Num();++I)
    {
        auto Node=MakeShared<FJsonObject>(); Node->SetStringField(TEXT("id"),TEXT("fallback_")+LexToString(I));
        Node->SetStringField(TEXT("operator"),P.Definition->DeterministicFallback[I].ToString());
        Node->SetObjectField(TEXT("bindings"),MakeShared<FJsonObject>());
        Node->SetObjectField(TEXT("content_bindings"),MakeShared<FJsonObject>());
        TArray<TSharedPtr<FJsonValue>> After;
        if (I>0) After.Add(MakeShared<FJsonValueString>(TEXT("fallback_")+LexToString(I-1)));
        Node->SetArrayField(TEXT("after"),After); Nodes.Add(MakeShared<FJsonValueObject>(Node));
    }
    Result->SetArrayField(TEXT("nodes"),Nodes); return Result;
}
bool ResolveValue(const TSharedPtr<FJsonValue>& Value,const TMap<FName,FOGEntityId>& Bindings,const TMap<FName,FOGContentId>& Content,
    TSharedPtr<FJsonValue>& Out,FString& Error)
{
    if (!Value) return false;
    if (Value->Type==EJson::String)
    {
        const FString Text=Value->AsString();
        if (Text.StartsWith(TEXT("$binding.")))
        {
            const auto* Bound=Bindings.Find(FName(*Text.RightChop(9)));
            if (!Bound || !Bound->IsValid()) { Error=TEXT("An installed operation has an unresolved participant binding."); return false; }
            Out=MakeShared<FJsonValueString>(Bound->ToString()); return true;
        }
        if (Text.StartsWith(TEXT("$content.")))
        {
            const auto* Bound=Content.Find(FName(*Text.RightChop(9)));
            if (!Bound || !Bound->IsValid()) { Error=TEXT("An installed operation has an unresolved content binding."); return false; }
            Out=MakeShared<FJsonValueString>(Bound->ToString()); return true;
        }
    }
    if (Value->Type==EJson::Object)
    {
        auto O=MakeShared<FJsonObject>();
        for (const auto& Pair:Value->AsObject()->Values)
        { TSharedPtr<FJsonValue> V; if (!ResolveValue(Pair.Value,Bindings,Content,V,Error)) return false; O->SetField(Pair.Key,V); }
        Out=MakeShared<FJsonValueObject>(O); return true;
    }
    if (Value->Type==EJson::Array)
    {
        TArray<TSharedPtr<FJsonValue>> Rows;
        for (const auto& Row:Value->AsArray())
        { TSharedPtr<FJsonValue> V; if (!ResolveValue(Row,Bindings,Content,V,Error)) return false; Rows.Add(V); }
        Out=MakeShared<FJsonValueArray>(Rows); return true;
    }
    Out=Value; return true;
}
bool ResolveEffects(const FPlanNode& Node,const FOGStrategicRuleContext& C,
    const TMap<FName,FOGContentId>& Content,TArray<FOGWorldStrategicEventEffect>& Effects,FObject& Receipt,FString& Error)
{
    Effects.Reset();
    for (const auto& Source:Node.Operator->Effects)
    {
        FObject Original; TSharedPtr<FJsonValue> Resolved;
        if (!Parse(Source.PayloadJson,Original,Error) || !ResolveValue(MakeShared<FJsonValueObject>(Original),C.Bindings,Content,Resolved,Error)) return false;
        FOGWorldStrategicEventEffect E=Source; E.PayloadJson=Json(Resolved->AsObject()); Effects.Add(E);
        FName Field=E.Kind==TEXT("individual_origin")?FName(TEXT("individual_origins")):E.Kind;
        if (Field==TEXT("individual_origins") || Field==TEXT("territorial_outcomes") || Field==TEXT("facility_outcomes") || Field==TEXT("geography_outcomes"))
        {
            const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr; TArray<TSharedPtr<FJsonValue>> Single;
            if (E.Kind==TEXT("individual_origin")) { Single.Add(Resolved); Rows=&Single; }
            else if (!Resolved->AsObject()->TryGetArrayField(TEXT("outcomes"),Rows)) return false;
            FString ArrayJson; FJsonSerializer::Serialize(*Rows,TJsonWriterFactory<>::Create(&ArrayJson));
            TArray<TSharedPtr<FJsonValue>> Actual;
            if (!FOGStrategicOutcomeScope::ResolveArray(ArrayJson,C,Actual,Error)) return false;
            const TArray<TSharedPtr<FJsonValue>>* Existing=nullptr;
            if (Receipt->TryGetArrayField(Field.ToString(),Existing)) { auto Combined=*Existing; Combined.Append(Actual); Actual=MoveTemp(Combined); }
            Receipt->SetArrayField(Field.ToString(),Actual);
        }
    }
    return true;
}
}

bool FOGIntelligenceService::RevalidatePrepared(const FOGIntelligencePreparedJob& P,int64 Tick,
    FObject& State,FObject& Current,FOGWorldEvent& Cause,FString& Error) const
{
    if (!Store.IsWriteTransactionActive() || !P.Definition.IsValid() || !P.Consumer ||
        !P.Consumer->ValidateResidency(Error))
    { if (Error.IsEmpty()) Error=TEXT("Intelligence settlement requires its live source and canonical gameplay transaction."); return false; }
    for (const auto& Consumer:P.ContentConsumers) if (!Consumer || !Consumer->ValidateResidency(Error)) return false;
    if (!Read(Store,P.JobId,TEXT("intelligence_job"),State,Error)) return false;
    if (Terminal(State)) return true;
    FString StoredStamp;
    if (!State->TryGetStringField(TEXT("context_stamp"),StoredStamp) || StoredStamp!=P.ContextStamp)
    { Error=TEXT("This intelligence response belongs to a superseded request."); return false; }
    auto& D=*P.Definition; FString Source,Fingerprint;
    if (!DefinitionSource(D,Source,Fingerprint,Error) || Fingerprint!=P.DefinitionFingerprint)
    { if (Error.IsEmpty()) Error=TEXT("Intelligence source changed during execution."); return false; }
    bool Found=false;
    if (!Store.TryReadWorldEvent(P.SourceEventId,Found,Cause,Error) || !Found || Cause.WorldTick>Tick) return false;
    FObject Memory;
    if (!Context(D,P.PerspectiveId,Cause,Tick,Current,Error) || !ThreadMemory(Store,State,D.MaximumMemoryJobs,Memory,Error)) return false;
    Current->SetObjectField(TEXT("thread_memory"),Memory);
    auto MemoryContext=RuleContext(P.PerspectiveId,Cause,Tick,Current); MemoryContext.PackageHost=Host;
    FOGIntelligenceContinuityService Continuity(Store); FObject Notes;
    if (!Continuity.Project(D,P.DefinitionFingerprint,P.ThreadId,MemoryContext,Notes,Error)) return false;
    Current->SetObjectField(TEXT("continuity_memory"),Notes); EvaluationFeedback(State,Current); FString Stamp;
    if (!Hash(Canonical(Current),Stamp,Error)) return false;
    if (Stamp!=P.ContextStamp) { Error=TEXT("Relevant canonical knowledge or circumstances changed; the proposal must be reconsidered."); return false; }
    return true;
}

bool FOGIntelligenceService::Settle(const FOGIntelligencePreparedJob& P,const FOGAsterionInvocationResult& Result,
    int64 Tick,const FOGWorldStrategicEffectExecutor& Execute,FString& Error)
{
    if (!Execute || Result.bCancelled)
    { Error=TEXT("Intelligence settlement requires an uncancelled result and the canonical effect executor."); return false; }
    FObject State,Current; FOGWorldEvent Cause;
    if (!RevalidatePrepared(P,Tick,State,Current,Cause,Error)) return false;
    if (Terminal(State)) return true;
    auto& D=*P.Definition; FString Stamp;
    FObject Proposal,NativeReply;
    const bool Deterministic=!Result.bSucceeded;
    if (Deterministic)
    {
        if (D.DeterministicFallback.IsEmpty()) { Error=Result.Error.IsEmpty()?TEXT("This responsibility is waiting for an operational intelligence package."):Result.Error; return false; }
        Proposal=Fallback(P);
    }
    else
    {
        const FObject* Output=nullptr;
        if (!Parse(Result.ReplyJson,NativeReply,Error) || !NativeReply->TryGetObjectField(TEXT("result"),Output)) return false;
        Proposal=*Output;
    }
    if (Id(Proposal,TEXT("job_id"))!=P.JobId || !Proposal->TryGetStringField(TEXT("context_stamp"),Stamp) || Stamp!=P.ContextStamp)
    { Error=TEXT("Intelligence output is not bound to the exact canonical request."); return false; }
    TArray<FPlanNode> Nodes;
    if (!Plan(Proposal,D,Current,Nodes,Error)) return false;
    auto C=RuleContext(P.PerspectiveId,Cause,Tick,Current); C.PackageHost=Host;
    FOGIntelligenceContinuityService Continuity(Store);
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,D.EligibilityJson,C,Eligible,Error)) return false;
    if (!Eligible) { Error=TEXT("The canonical circumstances no longer admit this responsibility."); return false; }
    // The entire causal DAG is atomic. Individual executors still enforce
    // ownership, availability, actual costs and their exact source witnesses.
    if (!Store.BeginTransaction(Error)) return false;
    bool Open=true;
    ON_SCOPE_EXIT { if (Open) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    TArray<TSharedPtr<FJsonValue>> Applied;
    TMap<FString,FOGEntityId> AppliedNodes;
    FOGIntelligenceContentAdmissionService Admission(Store,Host);
    for (const auto& Node:Nodes)
    {
        FOGStrategicRuleContext Step=C;
        for (const auto& Binding:Node.Bindings) Step.Bindings.Add(Binding.Key,Binding.Value);
        if (const auto* Target=Step.Bindings.Find(TEXT("target"))) Step.TargetId=*Target;
        if (const auto* Subject=Step.Bindings.Find(TEXT("subject"))) Step.SubjectId=*Subject;
        if (const auto* Location=Step.Bindings.Find(TEXT("location"))) Step.LocationId=*Location;
        if (const auto* Territory=Step.Bindings.Find(TEXT("territory"))) Step.TerritoryId=*Territory;
        Step.Evidence=MakeShared<FJsonObject>(); Step.Facts=MakeShared<FJsonObject>(); Step.Facts->Values=C.Facts->Values;
        TMap<FName,FOGContentId> Content; auto ContentEvidence=MakeShared<FJsonObject>();
        for (const auto& Slot:Node.Operator->ContentSlots)
        {
            const auto Selected=Node.ContentBindings.FindRef(Slot.Name);
            const auto* Entry=Current->GetArrayField(TEXT("installed_content")).FindByPredicate(
                [&](const auto& Value){return Value->AsObject()->GetStringField(TEXT("admission_id"))==Selected.ToString();});
            if (!Entry) { Error=TEXT("The selected content admission is absent from the retained canonical context."); return false; }
            const auto Source=(*Entry)->AsObject(); FOGContentId Id;
            if (!Admission.ResolveOperand(Selected,Source->GetStringField(TEXT("semantic_revision")),Slot.bProspectiveIntroduction,Step,Id,Error)) return false;
            Content.Add(Slot.Name,Id); ContentEvidence->SetObjectField(Slot.Name.ToString(),Source);
        }
        Step.Facts->SetObjectField(TEXT("content_bindings"),ContentEvidence);
        bool Allowed=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Node.Operator->RequirementsJson,Step,Allowed,Error)) return false;
        if (!Allowed) { Error=TEXT("An intelligence plan step no longer satisfies its actual gameplay prerequisites."); return false; }
        const auto NodeReceipt=Stable(P.JobId.ToString()+TEXT(":plan:")+P.ContextStamp+TEXT(":node:")+Node.Id);
        auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-plan-node.v1"));
        Payload->SetStringField(TEXT("intelligence_definition_id"),D.DefinitionId.ToString());
        Payload->SetStringField(TEXT("job_id"),P.JobId.ToString()); Payload->SetStringField(TEXT("thread_id"),P.ThreadId.ToString());
        Payload->SetStringField(TEXT("source_event_id"),P.SourceEventId.ToString()); Payload->SetStringField(TEXT("node_id"),Node.Id);
        Payload->SetStringField(TEXT("operator_id"),Node.Operator->OperatorId.ToString());
        Payload->SetStringField(TEXT("actor_id"),Step.ActorId.ToString()); Payload->SetStringField(TEXT("subject_id"),Step.SubjectId.ToString());
        Payload->SetStringField(TEXT("location_id"),Step.LocationId.ToString()); Payload->SetStringField(TEXT("target_id"),Step.TargetId.ToString());
        Payload->SetObjectField(TEXT("definition_provenance"),State->GetObjectField(TEXT("definition_provenance")));
        Payload->SetObjectField(TEXT("world_state_inputs"),Step.Evidence);
        Payload->SetObjectField(TEXT("content_operands"),ContentEvidence);
        Payload->SetStringField(TEXT("context_stamp"),P.ContextStamp); Payload->SetBoolField(TEXT("effects_applied"),true);
        Payload->SetBoolField(TEXT("deterministic_fallback"),Deterministic);
        TArray<FOGWorldStrategicEventEffect> Effects;
        if (!ResolveEffects(Node,Step,Content,Effects,Payload,Error)) return false;
        FOGWorldEvent Event; Event.EventId=NodeReceipt; Event.EventType=TEXT("world.strategic_resolved");
        Event.PrimaryEntity=P.PerspectiveId; Event.RelatedEntities={P.JobId,P.ThreadId,P.SourceEventId}; Event.WorldTick=Tick;
        for (const auto& Binding:Node.Bindings) Event.RelatedEntities.AddUnique(Binding.Value);
        Event.bChronicleEligible=false; Event.PayloadJson=Json(Payload);
        if (!Store.AppendWorldEvent(Event,Error)) return false;
        bool Succeeded=false; FString Failure;
        if (!Execute(Effects,Step,NodeReceipt,Succeeded,Failure,Error)) return false;
        if (!Succeeded) { Error=Failure.IsEmpty()?TEXT("The canonical executor declined a proposed intelligence operation."):Failure; return false; }
        bool Valid=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Node.Operator->PostconditionsJson,Step,Valid,Error)) return false;
        if (!Valid) { Error=TEXT("The proposed operation did not satisfy its installed postconditions."); return false; }
        Applied.Add(MakeShared<FJsonValueString>(NodeReceipt.ToString()));
        AppliedNodes.Add(Node.Id,NodeReceipt);
    }
    if (!Continuity.Apply(P,Proposal,C,AppliedNodes,Error)) return false;
    bool Goal=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,D.GoalSatisfiedJson,C,Goal,Error)) return false;
    State->SetStringField(TEXT("status"),Nodes.IsEmpty()?TEXT("no_action"):TEXT("applied"));
    State->SetObjectField(TEXT("accepted_proposal"),Proposal); State->SetArrayField(TEXT("applied_node_receipts"),Applied);
    State->SetBoolField(TEXT("deterministic_fallback"),Deterministic); State->SetBoolField(TEXT("goal_satisfied"),Goal);
    State->SetStringField(TEXT("settled_tick"),LexToString(Tick));
    if (!Deterministic)
    { State->SetStringField(TEXT("native_invocation_json"),Result.ReplyJson); State->SetStringField(TEXT("native_capabilities_json"),Result.CapabilitiesJson);
        if (!Result.OperationalKnowledgeJson.IsEmpty()) State->SetStringField(TEXT("operational_knowledge_json"),Result.OperationalKnowledgeJson); }
    else State->SetStringField(TEXT("fallback_reason"),Result.Error);
    const auto Settlement=Stable(P.JobId.ToString()+TEXT(":settled")); State->SetStringField(TEXT("settlement_receipt_id"),Settlement.ToString());
    FObject Thread; if (!Read(Store,P.ThreadId,TEXT("intelligence_thread"),Thread,Error)) return false;
    // A later concurrent cause keeps the thread open until its own goal is evaluated.
    if (Id(Thread,TEXT("last_job_id"))==P.JobId) Thread->SetStringField(TEXT("status"),Goal?TEXT("resolved"):TEXT("open"));
    Thread->SetStringField(TEXT("last_settlement_receipt_id"),Settlement.ToString());
    FOGWorldEvent Receipt; Receipt.EventId=Settlement; Receipt.EventType=TEXT("intelligence.plan_settled");
    Receipt.PrimaryEntity=P.PerspectiveId; Receipt.RelatedEntities={P.JobId,P.ThreadId,P.SourceEventId}; Receipt.WorldTick=Tick;
    Receipt.PayloadJson=Json(State); Receipt.bChronicleEligible=false;
    if (!Store.UpsertEntity(P.JobId,TEXT("intelligence_job"),Tick,Json(State),Error) ||
        !Store.UpsertEntity(P.ThreadId,TEXT("intelligence_thread"),Tick,Json(Thread),Error) || !Store.AppendWorldEvent(Receipt,Error) ||
        !Store.CommitTransaction(Error)) return false;
    Open=false; return true;
}

bool FOGIntelligenceService::EvaluateCombatInquiry(const FOGIntelligencePreparedJob& P,const FOGAsterionInvocationResult& Result,
    const FOGTurnBattle* Battle,int64 Tick,bool& bHandled,bool& bRetry,FString& Error)
{
    bHandled=false; bRetry=false;
    if (!Result.bSucceeded || Result.bCancelled) return true;
    FObject Reply; const FObject* Output=nullptr; FString Schema;
    if (!Parse(Result.ReplyJson,Reply,Error) || !Reply->TryGetObjectField(TEXT("result"),Output)) return false;
    if (!(*Output)->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.intelligence-combat-inquiry.v1")) return true;
    bHandled=true; const auto Request=*Output;
    FObject State,Current; FOGWorldEvent Cause;
    if (!RevalidatePrepared(P,Tick,State,Current,Cause,Error)) return false;
    if (Terminal(State)) return true;
    const auto& D=*P.Definition; FString Stamp,FactText;
    if (!Keys(Request,{TEXT("schema"),TEXT("job_id"),TEXT("context_stamp"),TEXT("battle_id"),TEXT("model_fact_key"),TEXT("scenarios")},Error) ||
        Id(Request,TEXT("job_id"))!=P.JobId || !Request->TryGetStringField(TEXT("context_stamp"),Stamp) || Stamp!=P.ContextStamp ||
        !Request->TryGetStringField(TEXT("model_fact_key"),FactText) || !D.CombatModelFactKeys.Contains(FName(*FactText)))
    { if (Error.IsEmpty()) Error=TEXT("The combat inquiry is not bound to its exact admitted perspective, model key and context."); return false; }
    const auto BattleId=Id(Request,TEXT("battle_id"));
    if (!BattleId.IsValid()) { Error=TEXT("A combat inquiry must name the actual encounter."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Knowledge=nullptr;
    if (!Current->TryGetArrayField(TEXT("knowledge"),Knowledge) || !Knowledge->ContainsByPredicate([&](const auto& Value)
        {
            if (!Value || Value->Type!=EJson::Object) return false;
            const auto Fact=Value->AsObject(); FString Key,Subject;
            return Fact->TryGetStringField(TEXT("key"),Key) && Key==FactText &&
                Fact->TryGetStringField(TEXT("subject"),Subject) && Subject==BattleId.ToString();
        }))
    { Error=TEXT("The requested model fact was not present in the perspective's actual retained context."); return false; }
    int64 Count=0; FString CountText; State->TryGetStringField(TEXT("combat_inquiry_count"),CountText);
    if (!CountText.IsEmpty() && (!LexTryParseString(Count,*CountText) || Count<0))
    { Error=TEXT("The combat inquiry work history is invalid."); return false; }
    if (Count>=D.MaximumCombatInquiriesPerContext)
    { Error=TEXT("The responsibility exhausted its combat inquiry grant for these unchanged circumstances."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Request->TryGetArrayField(TEXT("scenarios"),Rows) || Rows->IsEmpty() || Rows->Num()>D.MaximumCombatScenarios)
    { Error=TEXT("The requested combat scenarios exceed the responsibility's admitted work grant."); return false; }
    TArray<FOGCombatCandidateScenario> Scenarios; int64 ActionCount=0;
    for (const auto& Row:*Rows)
    {
        if (!Row || Row->Type!=EJson::Object) { Error=TEXT("A combat scenario must be a typed intent object."); return false; }
        const auto Object=Row->AsObject(); const TArray<TSharedPtr<FJsonValue>>* Actions=nullptr; FString Name;
        if (!Keys(Object,{TEXT("id"),TEXT("sample_id"),TEXT("actions")},Error) ||
            !Object->TryGetStringField(TEXT("id"),Name) || !Token(Name) || !Object->TryGetArrayField(TEXT("actions"),Actions) || Actions->IsEmpty())
        { if (Error.IsEmpty()) Error=TEXT("A combat scenario requires a stable ID and explicit action assumptions."); return false; }
        if (Actions->Num()>D.MaximumCombatActions-ActionCount)
        { Error=TEXT("The combat inquiry exceeds its complete action grant."); return false; }
        ActionCount+=Actions->Num(); FOGCombatCandidateScenario Scenario; Scenario.Id=FName(*Name);
        Scenario.SampleId=Id(Object,TEXT("sample_id"));
        for (const auto& Action:*Actions)
        {
            if (!Action || Action->Type!=EJson::Object) { Error=TEXT("A combat intent must be an object."); return false; }
            const auto IntentObject=Action->AsObject(); FString Skill; const TArray<TSharedPtr<FJsonValue>>* Targets=nullptr;
            if (!Keys(IntentObject,{TEXT("source_unit_id"),TEXT("skill_id"),TEXT("target_unit_ids")},Error) ||
                !IntentObject->TryGetStringField(TEXT("skill_id"),Skill) || !IntentObject->TryGetArrayField(TEXT("target_unit_ids"),Targets))
            { if (Error.IsEmpty()) Error=TEXT("A combat intent may select only an admitted source, skill and targets."); return false; }
            FOGCombatCandidateIntent Intent; Intent.SourceUnitId=Id(IntentObject,TEXT("source_unit_id")); Intent.SkillId=FOGContentId(Skill);
            TSet<FOGEntityId> Unique;
            for (const auto& Target:*Targets)
            {
                FString Text; FGuid Guid;
                if (!Target || !Target->TryGetString(Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid() || Unique.Contains(FOGEntityId(Guid)))
                { Error=TEXT("A combat intent contains an invalid or duplicate participant identity."); return false; }
                Unique.Add(FOGEntityId(Guid)); Intent.TargetUnitIds.Add(FOGEntityId(Guid));
            }
            Scenario.Actions.Add(MoveTemp(Intent));
        }
        Scenarios.Add(MoveTemp(Scenario));
    }
    FOGCombatCandidateEvaluationResult Evaluation;
    if (Battle && Battle->GetState().BattleId==BattleId)
    {
        FOGCombatCandidateGrant Grant; Grant.MaximumScenarios=D.MaximumCombatScenarios; Grant.MaximumActions=D.MaximumCombatActions;
        Grant.MaximumModelBytes=D.MaximumCombatModelBytes; Grant.MaximumExpansionUnits=D.MaximumCombatExpansionUnits;
        Grant.MaximumOutcomeBytes=D.MaximumCombatOutcomeBytes; Grant.MaximumLogEvents=D.MaximumCombatLogEvents;
        if (!FOGCombatCandidateEvaluation::EvaluateKnown(Store,*Battle,P.PerspectiveId,FName(*FactText),Tick,Scenarios,Grant,Evaluation,Error)) return false;
    }
    else
    {
        Evaluation.Availability=EOGCombatCandidateAvailability::IncompleteKnowledge;
        Evaluation.Detail=TEXT("The requested complete active combat model is unavailable.");
    }
    FString Availability;
    switch (Evaluation.Availability)
    {
    case EOGCombatCandidateAvailability::Available: Availability=TEXT("conditional_results"); break;
    case EOGCombatCandidateAvailability::IncompleteKnowledge: Availability=TEXT("incomplete_knowledge_no_estimate"); break;
    case EOGCombatCandidateAvailability::UnsupportedModel: Availability=TEXT("unsupported_model_no_estimate"); break;
    case EOGCombatCandidateAvailability::GrantExhausted: Availability=TEXT("inquiry_grant_exhausted_no_estimate"); break;
    case EOGCombatCandidateAvailability::Cancelled: Availability=TEXT("cancelled_no_estimate"); break;
    }
    ++Count;
    auto Feedback=MakeShared<FJsonObject>(); Feedback->SetStringField(TEXT("availability"),Availability);
    Feedback->SetStringField(TEXT("detail"),Evaluation.Detail); Feedback->SetBoolField(TEXT("canonical_truth"),false);
    Feedback->SetBoolField(TEXT("is_conditional_simulation"),true);
    if (!Evaluation.EvidenceJson.IsEmpty())
    {
        FObject Evidence;
        if (!Parse(Evaluation.EvidenceJson,Evidence,Error)) return false;
        Feedback->SetObjectField(TEXT("conditional_evidence"),Evidence);
    }
    if (!RecordInquiryFeedback(Store,P,Result,State,TEXT("combat"),Count,Tick,Request,Feedback,{BattleId},Error)) return false;
    // The final permitted inquiry still gets one real follow-up invocation to
    // consume its evidence. A subsequent inquiry is refused before simulation.
    bRetry=true; return true;
}

bool FOGIntelligenceService::EvaluateDispatchInquiry(const FOGIntelligencePreparedJob& P,const FOGAsterionInvocationResult& Result,
    int64 Tick,bool& bHandled,bool& bRetry,FString& Error)
{
    bHandled=false; bRetry=false;
    if (!Result.bSucceeded || Result.bCancelled) return true;
    FObject Reply; const FObject* Output=nullptr; FString Schema;
    if (!Parse(Result.ReplyJson,Reply,Error) || !Reply->TryGetObjectField(TEXT("result"),Output)) return false;
    if (!(*Output)->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.intelligence-dispatch-inquiry.v1")) return true;
    bHandled=true; const auto Request=*Output;
    FObject State,Current; FOGWorldEvent Cause;
    if (!RevalidatePrepared(P,Tick,State,Current,Cause,Error)) return false;
    if (Terminal(State)) return true;
    const auto& D=*P.Definition; FString Stamp;
    if (!D.bAllowDispatchInquiries || !Keys(Request,{TEXT("schema"),TEXT("job_id"),TEXT("context_stamp"),TEXT("candidates")},Error) ||
        Id(Request,TEXT("job_id"))!=P.JobId || !Request->TryGetStringField(TEXT("context_stamp"),Stamp) || Stamp!=P.ContextStamp)
    { if (Error.IsEmpty()) Error=TEXT("The Dispatch inquiry lacks its installed authority or exact request/context binding."); return false; }
    int64 Count=0; FString CountText; State->TryGetStringField(TEXT("dispatch_inquiry_count"),CountText);
    if (!CountText.IsEmpty() && (!LexTryParseString(Count,*CountText) || Count<0))
    { Error=TEXT("The Dispatch inquiry work history is invalid."); return false; }
    if (Count>=D.MaximumDispatchInquiriesPerContext)
    { Error=TEXT("The responsibility exhausted its Dispatch inquiry grant for these unchanged circumstances."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Request->TryGetArrayField(TEXT("candidates"),Rows) || Rows->IsEmpty() || Rows->Num()>D.MaximumDispatchCandidates)
    { Error=TEXT("The Dispatch inquiry exceeds its complete candidate grant."); return false; }
    TArray<FOGDispatchCandidate> Candidates; TArray<FOGEntityId> Related; int64 Selections=0;
    for (const auto& Row:*Rows)
    {
        if (!Row || Row->Type!=EJson::Object) { Error=TEXT("A Dispatch candidate must be a typed object."); return false; }
        const auto Object=Row->AsObject(); FString Name; const TArray<TSharedPtr<FJsonValue>>* People=nullptr;
        if (!Keys(Object,{TEXT("id"),TEXT("content_admission_id"),TEXT("territory_id"),TEXT("participant_ids")},Error) ||
            !Object->TryGetStringField(TEXT("id"),Name) || !Token(Name) || !Object->TryGetArrayField(TEXT("participant_ids"),People) ||
            People->IsEmpty() || People->Num()>D.MaximumDispatchParticipantSelections-Selections)
        { if (Error.IsEmpty()) Error=TEXT("A Dispatch candidate has invalid identity or participant work scope."); return false; }
        Selections+=People->Num(); FOGDispatchCandidate Candidate; Candidate.Id=FName(*Name);
        Candidate.ContentAdmissionId=Id(Object,TEXT("content_admission_id")); Candidate.TerritoryId=Id(Object,TEXT("territory_id"));
        if (!Candidate.ContentAdmissionId.IsValid() || !Candidate.TerritoryId.IsValid())
        { Error=TEXT("A Dispatch candidate must select an actual semantic admission and Territory."); return false; }
        Related.AddUnique(Candidate.TerritoryId);
        for (const auto& Person:*People)
        {
            FString Text; FGuid Guid;
            if (!Person || !Person->TryGetString(Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid())
            { Error=TEXT("A Dispatch participant must be an actual independent entity identity."); return false; }
            Candidate.Participants.Add(FOGEntityId(Guid)); Related.AddUnique(FOGEntityId(Guid));
        }
        Candidates.Add(MoveTemp(Candidate));
    }
    auto Context=RuleContext(P.PerspectiveId,Cause,Tick,Current); Context.PackageHost=Host;
    FOGDispatchInquiryGrant Grant; Grant.MaximumCandidates=D.MaximumDispatchCandidates;
    Grant.MaximumParticipantSelections=D.MaximumDispatchParticipantSelections; Grant.MaximumEvidenceBytes=D.MaximumDispatchEvidenceBytes;
    FObject Evidence;
    if (!FOGDispatchCandidateEvaluation::Evaluate(Store,Host,Context,Current,Candidates,Grant,Evidence,Error)) return false;
    ++Count;
    auto Feedback=MakeShared<FJsonObject>(); Feedback->SetStringField(TEXT("availability"),TEXT("current_launch_admission"));
    Feedback->SetStringField(TEXT("detail"),TEXT("Actual source-bound owner command previews; no future mission outcome or completion is predicted."));
    Feedback->SetBoolField(TEXT("is_conditional_simulation"),false); Feedback->SetObjectField(TEXT("command_admission_evidence"),Evidence);
    if (!RecordInquiryFeedback(Store,P,Result,State,TEXT("dispatch"),Count,Tick,Request,Feedback,Related,Error)) return false;
    bRetry=true; return true;
}

bool FOGIntelligenceService::Defer(const FOGIntelligencePreparedJob& P,const FOGAsterionInvocationResult& Result,
    int64 Tick,const FString& Reason,bool& bRetry,FString& Error)
{
    bRetry=false;
    if (!Store.IsWriteTransactionActive()) { Error=TEXT("Intelligence deferral needs canonical transaction ownership."); return false; }
    FObject State; if (!Read(Store,P.JobId,TEXT("intelligence_job"),State,Error)) return false;
    if (Terminal(State)) return true;
    State->SetStringField(TEXT("status"),TEXT("waiting")); State->SetStringField(TEXT("failure_reason"),Reason);
    State->SetStringField(TEXT("deferred_tick"),LexToString(Tick));
    if (Result.bSucceeded && P.Definition.IsValid())
    {
        FObject Reply; FString ParseError; const FObject* Proposal=nullptr;
        if (Parse(Result.ReplyJson,Reply,ParseError) && Reply->TryGetObjectField(TEXT("result"),Proposal))
        {
            auto Feedback=MakeShared<FJsonObject>(); Feedback->SetStringField(TEXT("context_stamp"),P.ContextStamp);
            Feedback->SetStringField(TEXT("grounding_stamp"),P.GroundingStamp); Feedback->SetStringField(TEXT("reason"),Reason);
            Feedback->SetStringField(TEXT("world_tick"),LexToString(Tick)); Feedback->SetBoolField(TEXT("applied"),false);
            Feedback->SetBoolField(TEXT("is_simulation"),false); Feedback->SetObjectField(TEXT("rejected_proposal"),*Proposal);
            // This follows the owning runtime's complete rollback. It is actual
            // rejection feedback, not a fictional mechanical outcome forecast.
            int64 Replans=0; FString Text; State->TryGetStringField(TEXT("replan_count"),Text);
            if (!Text.IsEmpty() && (!LexTryParseString(Replans,*Text) || Replans<0 || Replans==MAX_int64))
            { Error=TEXT("Intelligence replan history is invalid."); return false; }
            ++Replans; State->SetStringField(TEXT("replan_count"),LexToString(Replans));
            Feedback->SetStringField(TEXT("replan_index"),LexToString(Replans));
            State->SetObjectField(TEXT("last_evaluation"),Feedback);
            bRetry=Replans<=P.Definition->MaximumReplansPerContext;
        }
    }
    return Store.UpsertEntity(P.JobId,TEXT("intelligence_job"),Tick,Json(State),Error);
}
bool FOGIntelligenceService::Cancel(const FOGEntityId& Job,int64 Tick,const FString& Reason,FString& Error)
{
    if (!Store.IsWriteTransactionActive()) { Error=TEXT("Intelligence cancellation needs canonical transaction ownership."); return false; }
    FObject State; if (!Read(Store,Job,TEXT("intelligence_job"),State,Error)) return false;
    if (Terminal(State)) return true;
    State->SetStringField(TEXT("status"),TEXT("cancelled")); State->SetStringField(TEXT("cancellation_reason"),Reason);
    State->SetStringField(TEXT("cancelled_tick"),LexToString(Tick));
    FOGWorldEvent Event; Event.EventId=Stable(Job.ToString()+TEXT(":cancelled")); Event.EventType=TEXT("intelligence.work_cancelled");
    Event.PrimaryEntity=Id(State,TEXT("perspective_id")); Event.RelatedEntities={Job}; Event.WorldTick=Tick; Event.PayloadJson=Json(State);
    return Store.UpsertEntity(Job,TEXT("intelligence_job"),Tick,Json(State),Error) && Store.AppendWorldEvent(Event,Error);
}

bool FOGIntelligenceService::MaterializeSources(FOGAsterionInvocation& Invocation,
    const TSharedRef<FOGAsterionCancellation,ESPMode::ThreadSafe>& Cancellation,FString& Error)
{
    auto Copy=[&](FOGAsterionPinnedSource& Source)
    {
        if (Cancellation->IsCancelled()) { Error=TEXT("Intelligence source materialization was cancelled."); return false; }
        // The source is already under an actual retained package-file lease.
        // Rust needs a physical immutable file; mounted pak paths are not OS paths.
        const FString Directory=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("IntelligenceSources"),Source.Sha256);
        const FString Destination=FPaths::ConvertRelativePathToFull(FPaths::Combine(Directory,TEXT("source.asterion")));
        auto& Files=IFileManager::Get(); FString Hash,Ignored;
        if (Files.FileExists(*Destination) && FOGLocallyInstalledPackageProvider::HashFileSha256(Destination,Hash,Ignored) && Hash==Source.Sha256)
        { Source.Path=Destination; return true; }
        if (!Files.MakeDirectory(*Directory,true)) { Error=TEXT("Cannot create the disposable exact-source cache."); return false; }
        const FString Temporary=Destination+TEXT(".")+FGuid::NewGuid().ToString(EGuidFormats::Digits)+TEXT(".pending");
        bool Published=false;
        ON_SCOPE_EXIT { if (!Published) Files.Delete(*Temporary,false,true); };
        TUniquePtr<FArchive> Input(Files.CreateFileReader(*Source.Path));
        TUniquePtr<FArchive> Output(Files.CreateFileWriter(*Temporary));
        if (!Input || !Output) { Error=TEXT("Cannot materialize an installed Asterion source."); return false; }
        int64 Remaining=Input->TotalSize(); TArray<uint8> Buffer; Buffer.SetNumUninitialized(1024*1024);
        if (Remaining<=0) { Error=TEXT("The installed Asterion source is empty."); return false; }
        while (Remaining>0)
        {
            if (Cancellation->IsCancelled()) { Error=TEXT("Intelligence source materialization was cancelled."); return false; }
            const int32 Count=static_cast<int32>(FMath::Min<int64>(Remaining,Buffer.Num()));
            Input->Serialize(Buffer.GetData(),Count); Output->Serialize(Buffer.GetData(),Count);
            if (Input->IsError() || Output->IsError()) { Error=TEXT("Asterion source bytes could not be copied completely."); return false; }
            Remaining-=Count;
        }
        Output->Flush(); const bool Failed=Output->IsError() || !Output->Close(); Input->Close(); Output.Reset(); Input.Reset();
        if (Failed || !FOGLocallyInstalledPackageProvider::HashFileSha256(Temporary,Hash,Error) || Hash!=Source.Sha256)
        { if (Error.IsEmpty()) Error=TEXT("Materialized Asterion bytes differ from their admitted source hash."); return false; }
        // Two jobs may materialize the same immutable pin. Verify any winner;
        // never overwrite bytes that a live SDK session may already retain.
        if (Files.FileExists(*Destination))
        {
            if (!FOGLocallyInstalledPackageProvider::HashFileSha256(Destination,Hash,Error) || Hash!=Source.Sha256)
            { Error=TEXT("An existing intelligence cache entry conflicts with its content identity."); return false; }
            Files.Delete(*Temporary,false,true);
        }
        else if (!Files.Move(*Destination,*Temporary,false,false,false,true))
        { Error=TEXT("The exact Asterion source cache could not be published."); return false; }
        Published=true; Source.Path=Destination; return true;
    };
    if (!Copy(Invocation.Source)) return false;
    for (auto& Dependency:Invocation.Dependencies) if (!Copy(Dependency)) return false;
    return true;
}
