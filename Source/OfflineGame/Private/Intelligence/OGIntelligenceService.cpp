#include "Intelligence/OGIntelligenceService.h"
#include "OGMaterializedSource.h"
#include "OGGroundedKnowledge.h"
#include "OGIdentityPerspective.h"
#include "OGNarrativeBelief.h"
#include "World/OGIndividualObservation.h"
#include "World/OGCharacterWorldStateService.h"
#include "Narrative/OGNarrativeChronicle.h"
#include "Intelligence/OGIntelligenceContentAdmissionService.h"
#include "Intelligence/OGIntelligenceContinuityService.h"
#include "Intelligence/OGNarrativeAuthorshipService.h"
#include "Intelligence/OGCombatCandidateEvaluation.h"
#include "Combat/OGCombatIntentKnowledge.h"
#include "OGGroundedTurnPreference.h"
#include "OGPersonalAgency.h"
#include "OGKnownInvention.h"
#include "Intelligence/OGDispatchCandidateEvaluation.h"
#include "Intelligence/OGIntelligenceLearnedTechniqueContext.h"
#include "Intelligence/OGIntelligenceMemoryContext.h"
#include "Intelligence/OGIntelligenceOutcomeFeedback.h"
#include "Intelligence/OGIntelligenceDomainConceptContext.h"
#include "World/OGDomainConceptSynthesis.h"
#include "World/OGIndividualAutonomyService.h"
#include "World/OGEcologySourceState.h"
#include "World/OGSharedWorldStateService.h"
#include "Progression/OGCharacterAdvancementService.h"
#include "Runtime/OGLocallyInstalledPackageProvider.h"
#include "World/OGStrategicOutcomeScope.h"
#include "World/OGSovereigntyService.h"
#include "Dom/JsonObject.h"
#include "IPlatformCrypto.h"
#include "PlatformCryptoTypes.h"
#include "JsonObjectConverter.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/ScopeLock.h"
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
#include "OGEcologyPerspective.inl"

bool IssuedOutcome(const UOGIntelligenceDefinition& D,const FOGWorldEvent& Event)
{
    return D.Perspective==EOGIntelligencePerspective::Individual &&
        (D.Responsibility==TEXT("ruler_strategy") || D.Responsibility==TEXT("dispatch_composition")) &&
        (Event.EventType==TEXT("dispatch.authored_resolved") || Event.EventType==TEXT("dispatch.gathering_resolved") ||
         Event.EventType==TEXT("logistics.resolved") || Event.EventType==TEXT("foundation.strategy.project_refreshed") ||
         Event.EventType==TEXT("foundation.strategy.project_started"));
}
// A retained catalog can contain many completed battles. Select the one
// current decision by its exact private receipt, not by a lexicographic
// slice of every old model or by importing the engine battle directly.
bool CurrentDecisionFact(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,
    const FOGWorldEvent& Event,const FOGEntityId& Participant,int64 Tick,
    TArray<FOGKnowledgeFactRecord>& Facts,bool& More,FString& Error)
{
    if (D.Perspective!=EOGIntelligencePerspective::Individual || D.Responsibility!=TEXT("combat_tactics") ||
        Event.EventType!=TEXT("knowledge.belief_resolved") || Event.PrimaryEntity!=Participant ||
        Event.WorldTick>Tick || D.MaximumContextFacts<=0) return true;
    FObject Body; const FObject* Proof=nullptr; FString Name; bool Accessible=false;
    if (!Parse(Event.PayloadJson,Body,Error)) return false;
    if (!Body->TryGetObjectField(TEXT("knowledge_fact"),Proof) || !Proof ||
        !(*Proof)->TryGetStringField(TEXT("fact_key"),Name) || Name.IsEmpty() || Name.Len()>=NAME_SIZE ||
        !(*Proof)->TryGetBoolField(TEXT("accessible"),Accessible) || !Accessible ||
        Id(*Proof,TEXT("owner_id"))!=Participant) return true;
    const auto Subject=Id(*Proof,TEXT("subject_id")); const FName Key(*Name);
    if (!Subject.IsValid() || !Event.RelatedEntities.Contains(Subject) ||
        !D.CombatModelFactKeys.Contains(Key) || !D.ContextFactKeys.Contains(Key)) return true;
    bool Found=false,Visible=false; FOGKnowledgeFactRecord Fact;
    if (!Store.TryReadKnowledgeFact(Participant,Key,Subject,Found,Fact,Error)) return false;
    if (!Found || Fact.OwnerEntityId!=Participant || Fact.SubjectEntityId!=Subject ||
        Fact.FactKey!=Key || Fact.SourceEventId!=Event.EventId || Fact.UpdatedWorldTick>Tick ||
        Fact.LearnedWorldTick>Tick || Fact.BeliefState==TEXT("unavailable")) return true;
    if (!OGGroundedKnowledge::Verify(Store,Fact,Tick,Visible,Error)) return false;
    if (!Visible) return true;
    if (Facts.Num()>=D.MaximumContextFacts)
    { Facts.Pop(EAllowShrinking::No); More=true; }
    Facts.Insert(MoveTemp(Fact),0);
    return true;
}

bool TacticalSettlement(const UOGIntelligenceDefinition& D,const FOGWorldEvent& Event)
{
    return D.Perspective==EOGIntelligencePerspective::Individual &&
        (D.Responsibility==TEXT("combat_tactics") || D.Responsibility==TEXT("character_psychology")) &&
        (Event.EventType==TEXT("combat.turn_action_resolved") || Event.EventType==TEXT("combat.world_impact_resolved") ||
         Event.EventType==TEXT("combat.world_projectile_contact"));
}
bool CombatPerspective(IOGWorldStore& Store,const FOGWorldEvent& Source,const FOGEntityId& Participant,int64 Tick,
    FObject& Personal,FString& Error)
{
    Personal.Reset(); bool Found=false; FOGWorldEvent Actual; FObject Body;
    if (!Store.TryReadWorldEvent(Source.EventId,Found,Actual,Error)) return false;
    if (!Found || Actual.EventType!=Source.EventType || Actual.EventId!=Source.EventId || Actual.WorldTick>Tick ||
        Actual.WorldTick!=Source.WorldTick || Actual.PrimaryEntity!=Source.PrimaryEntity ||
        Actual.RelatedEntities!=Source.RelatedEntities || Actual.PayloadJson!=Source.PayloadJson)
    { Error=TEXT("Combat observation no longer matches the original receipt."); return false; }
    if (!Parse(Actual.PayloadJson,Body,Error)) return false;
    OGCombatIntentKnowledge::ProjectParticipant(Actual,Body,Participant,Personal);
    return true;
}
// A Journal command belongs to the player. A psychology inquiry belongs
// to the actual subject, and only while its independently stored record
// still names this exact command. Never project the player interface here.
bool WitnessedDecision(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FOGWorldEvent& Source,
    const FOGEntityId& Observer,int64 Tick,FObject& Personal,FString& Error)
{
    Personal.Reset();
    if (D.Responsibility!=TEXT("character_psychology") || !D.ObservedEventTypes.Contains(Source.EventType) ||
        D.Perspective!=EOGIntelligencePerspective::Individual || Source.EventType!=OGNarrative::NarrativeReceiptType ||
        !Observer.IsValid() || Source.WorldTick<0 || Source.WorldTick>Tick) return true;
    bool Found=false; FOGWorldEvent Actual; FObject Body,Projected;
    if (!Store.TryReadWorldEvent(Source.EventId,Found,Actual,Error)) return false;
    if (!Found || Actual.EventType!=Source.EventType || Actual.EventId!=Source.EventId ||
        Actual.WorldTick!=Source.WorldTick || Actual.PrimaryEntity!=Source.PrimaryEntity ||
        Actual.RelatedEntities!=Source.RelatedEntities || !Actual.PayloadJson.Equals(Source.PayloadJson,ESearchCase::CaseSensitive))
        return true;
    if (!Parse(Actual.PayloadJson,Body,Error)) return false;
    if (!OGIndividualObservation::Project(Actual,Observer,Body,Projected)) return true;
    const auto Counterpart=OGIndividualObservation::PerceivedSource(Actual,Projected);
    TArray<TSharedPtr<FJsonValue>> Current;
    bool Complete=true;
    for (const auto& Item:Projected->GetArrayField(TEXT("witnessed_facts")))
    {
        const auto Row=Item->AsObject();
        const FString Key=TEXT("noworld.narrative.witness.")+Row->GetStringField(TEXT("fact_id"));
        if (Key.Len()>=NAME_SIZE) continue;
        FOGKnowledgeFactRecord Fact; bool Accessible=false;
        if (!Store.TryReadKnowledgeFact(Observer,FName(*Key),Counterpart,Found,Fact,Error)) return false;
        if (!Found || Fact.OwnerEntityId!=Observer || Fact.SubjectEntityId!=Counterpart ||
            Fact.SourceEventId!=Actual.EventId || Fact.FactKey!=FName(*Key)) continue;
        if (!OGGroundedKnowledge::Verify(Store,Fact,Tick,Accessible,Error)) return false;
        if (!Accessible) continue;
        if (Current.Num()>=D.MaximumContextFacts) { Complete=false; break; }
        Current.Add(Item);
    }
    if (Current.IsEmpty()) return true;
    Personal=Projected;
    Personal->SetArrayField(TEXT("witnessed_facts"),MoveTemp(Current));
    Personal->SetBoolField(TEXT("complete"),Complete);
    return true;
}

bool UsesActionPrincipal(const UOGIntelligenceDefinition& D,const FOGWorldEvent& Event)
{
    const FName Kind=D.PerspectiveEntityKind;
    return (D.PerspectiveEntities.IsEmpty() || (D.Perspective==EOGIntelligencePerspective::Individual &&
        D.Responsibility==TEXT("character_psychology"))) && Event.EventType==TEXT("individual.action_resolved") &&
        (Kind==TEXT("ruler") || Kind==TEXT("npc") || Kind==TEXT("character_manifestation") || Kind==TEXT("protagonist"));
}

// An individual.action_resolved receipt is addressed to its persistent
// autonomy runtime. It is not addressed to the target, effect authority or
// every party mentioned in its payload. Bind the participating actor from
// the exact journal entry and retained profile, also on every revalidation.
bool ActionPrincipal(IOGWorldStore& Store,const FOGWorldEvent& Source,int64 Tick,FOGEntityId& Actor,FObject& Feedback,FString& Error)
{
    Actor={}; Feedback.Reset();
    if (Source.EventType!=TEXT("individual.action_resolved") || !Source.EventId.IsValid() ||
        !Source.PrimaryEntity.IsValid() || Source.WorldTick<0 || Source.WorldTick>Tick) return true;
    FOGWorldEvent Actual; bool Found=false;
    if (!Store.TryReadWorldEvent(Source.EventId,Found,Actual,Error)) return false;
    if (!Found || Actual.EventType!=Source.EventType || Actual.PrimaryEntity!=Source.PrimaryEntity ||
        Actual.WorldTick!=Source.WorldTick || Actual.PayloadJson!=Source.PayloadJson || Actual.RelatedEntities!=Source.RelatedEntities) return true;
    FObject Body; FString Ignored;
    if (!Parse(Actual.PayloadJson,Body,Ignored)) return true;
    const auto Person=Id(Body,TEXT("individual_id")),Target=Id(Body,TEXT("target_id"));
    if (!Person.IsValid() || !Target.IsValid() || Actual.PrimaryEntity!=FOGIndividualAutonomyService::RuntimeIdFor(Person) ||
        !Actual.RelatedEntities.Contains(Person) || !Actual.RelatedEntities.Contains(Target)) return true;
    FName Kind; FString Text; int64 Revision=0;
    if (!Store.TryReadEntity(Actual.PrimaryEntity,Found,Kind,Text,Revision,Error)) return false;
    FObject State; const FObject* Provenance=nullptr; const FObject* Admitted=nullptr; const FObject* Context=nullptr;
    FString Schema,Created,Stage,Action,Objective,Declared; int64 Started=-1; bool Effects=false;
    if (!Found || Kind!=TEXT("individual_autonomy") || !Parse(Text,State,Ignored) ||
        !State->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("individual_autonomy.v1") ||
        Id(State,TEXT("actor_id"))!=Person || !State->TryGetStringField(TEXT("created_tick"),Created) ||
        !LexTryParseString(Started,*Created) || Started<0 || Created!=LexToString(Started) || Started>Actual.WorldTick ||
        !State->TryGetObjectField(TEXT("provenance"),Admitted) || !Body->TryGetObjectField(TEXT("provenance"),Provenance) ||
        Canonical(*Provenance)!=Canonical(*Admitted) || !Body->TryGetObjectField(TEXT("actual_context"),Context) ||
        !Body->TryGetStringField(TEXT("action_id"),Action) || Action.IsEmpty() ||
        !(*Context)->TryGetStringField(TEXT("action_id"),Declared) || Declared!=Action ||
        !Body->TryGetStringField(TEXT("objective_id"),Objective) || Objective.IsEmpty() ||
        !(*Context)->TryGetStringField(TEXT("objective_id"),Declared) || Declared!=Objective ||
        !Body->TryGetBoolField(TEXT("effects_applied"),Effects) || !Body->TryGetStringField(TEXT("stage"),Stage) ||
        (Stage!=TEXT("start") && Stage!=TEXT("success") && Stage!=TEXT("failure") && Stage!=TEXT("abort"))) return true;
    if (Stage!=TEXT("start"))
    {
        const auto Parent=Id(Body,TEXT("parent_action_id"));
        if (!Parent.IsValid() || Parent==Actual.EventId) return true;
        FOGWorldEvent Request; FObject Original;
        if (!Store.TryReadWorldEvent(Parent,Found,Request,Error)) return false;
        if (!Found || Request.EventType!=Actual.EventType || Request.PrimaryEntity!=Actual.PrimaryEntity ||
            Request.WorldTick<Started || Request.WorldTick>Actual.WorldTick || !Request.RelatedEntities.Contains(Person) ||
            !Request.RelatedEntities.Contains(Target) || !Parse(Request.PayloadJson,Original,Ignored) ||
            Id(Original,TEXT("individual_id"))!=Person || Id(Original,TEXT("target_id"))!=Target ||
            !Original->TryGetStringField(TEXT("stage"),Declared) || Declared!=TEXT("start") ||
            !Original->TryGetStringField(TEXT("objective_id"),Declared) || Declared!=Objective ||
            !Original->TryGetStringField(TEXT("action_id"),Declared) || Declared!=Action ||
            !Original->TryGetObjectField(TEXT("provenance"),Provenance) || Canonical(*Provenance)!=Canonical(*Admitted)) return true;
    }
    Actor=Person;
    Feedback=MakeShared<FJsonObject>();
    Feedback->SetStringField(TEXT("action_id"),Action); Feedback->SetStringField(TEXT("objective_id"),Objective);
    Feedback->SetStringField(TEXT("stage"),Stage); Feedback->SetBoolField(TEXT("effects_applied"),Effects);
    return true;
}

bool VerifiedPerspectiveFacts(IOGWorldStore& Store,const FOGEntityId& Owner,int64 Tick,const TArray<FName>& Keys,
    const FOGEntityId& Cause,int32 Limit,TArray<FOGKnowledgeFactRecord>& Facts,bool& More,bool& Witness,FString& Error)
{
    bool HasPossibleWitness=false;
    const int32 Window=Limit>0 && Limit<MAX_int32?Limit+1:Limit;
    if (!Store.ProjectOwnerKnowledge(Owner,Tick,Keys,Cause,Window,Facts,More,HasPossibleWitness,Error)) return false;
    Witness=false;
    if (Cause.IsValid() && !HasPossibleWitness) { Facts.Reset(); More=false; return true; }
    const auto Verify=[&](const FOGKnowledgeFactRecord& Fact,bool& Visible)
    {
        Visible=false;
        if (Fact.OwnerEntityId!=Owner || Fact.BeliefState==TEXT("unavailable") || !Fact.SourceEventId.IsValid()) return true;
        return OGGroundedKnowledge::Verify(Store,Fact,Tick,Visible,Error);
    };
    for (int32 Index=Facts.Num()-1;Index>=0;--Index)
    {
        bool Visible=false; if (!Verify(Facts[Index],Visible)) return false;
        if (!Visible) { Facts.RemoveAt(Index); continue; }
        if (Cause.IsValid() && Facts[Index].SourceEventId==Cause) Witness=true;
    }
    if ((!More || Facts.Num()>Limit) && (!Cause.IsValid() || Witness))
    {
        More=Facts.Num()>Limit;
        if (More) Facts.SetNum(Limit);
        return true;
    }
    // A withdrawn fact must not starve a later admissible fact, set a false
    // truncation flag, or witness a cause outside the requested prefix.
    // Refill in the planner's exact existing order with bounded residency.
    Facts.Reset(); More=false;
    const auto Later=[](const FOGKnowledgeFactRecord& A,const FOGKnowledgeFactRecord& B)
    { return B.FactKey.ToString()+B.SubjectEntityId.ToString()<A.FactKey.ToString()+A.SubjectEntityId.ToString(); };
    FOGKnowledgeFactCursor Cursor;
    do
    {
        TArray<FOGKnowledgeFactPageEntry> Page; FOGKnowledgeFactCursor Next;
        if (!Store.ListKnowledgeFactsPage(Owner,Tick,128,Cursor,Page,Next,Error)) return false;
        for (auto& Entry:Page)
        {
            auto& Fact=Entry.Fact;
            const bool Requested=Keys.Contains(Fact.FactKey);
            const bool Relevant=Cause.IsValid() && Fact.SourceEventId==Cause;
            if (!Requested && !Relevant) continue;
            bool Visible=false; if (!Verify(Fact,Visible)) return false;
            if (!Visible) continue;
            Witness|=Relevant;
            if (!Requested) continue;
            if (Facts.Num()==Limit)
            {
                More=true;
                if (!Later(Facts.HeapTop(),Fact)) continue;
                Facts.HeapPopDiscard(Later,EAllowShrinking::No);
            }
            Facts.HeapPush(MoveTemp(Fact),Later);
        }
        if (Next.IsValid() && (Page.IsEmpty() || !Next.Follows(Cursor) || !(Next==Page.Last().Cursor)))
        { Error=TEXT("Individual Knowledge projection lost its exact continuation."); return false; }
        Cursor=Next;
    } while (Cursor.IsValid());
    Facts.Sort([&](const auto& A,const auto& B){return Later(B,A);});
    return true;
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
bool ThreadMemory(IOGWorldStore& Store,const FObject& State,int32 Maximum,int64 Tick,
    bool bWorldAuthor,const FOGWorldEvent& CurrentCause,FObject& Memory,FString& Error)
{
    Memory=MakeShared<FJsonObject>(); auto Prior=Id(State,TEXT("previous_job_id"));
    TArray<TSharedPtr<FJsonValue>> History; TSet<FOGEntityId> Seen;
    int32 RemainingEffects=256,RemainingNodes=256;
    bool OutcomesComplete=true;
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
        if (!bWorldAuthor && PriorState->HasField(TEXT("personal_action_cause")))
        {
            FOGWorldEvent Actual; bool Exists=false;
            if (!Store.TryReadWorldEvent(Id(PriorState,TEXT("source_event_id")),Exists,Actual,Error)) return false;
            FOGEntityId Person; FObject Feedback;
            if (Exists && !ActionPrincipal(Store,Actual,Tick,Person,Feedback,Error)) return false;
            if (Feedback && Person==Id(State,TEXT("perspective_id")))
            {
                if (!OGPersonalAgency::Compare(Store,Actual,Person,Id(State,TEXT("thread_id")),Tick,Feedback,Error)) return false;
                if (Feedback->HasField(TEXT("lived_comparison")))
                    Item->SetObjectField(TEXT("own_action_result"),Feedback);
            }
        }
        if (!bWorldAuthor && PriorState->HasField(TEXT("issued_operation_cause")))
        {
            FOGWorldEvent Source; bool Exists=false; FOGEntityId Sponsor; FObject Realized;
            if (!Store.TryReadWorldEvent(Id(PriorState,TEXT("source_event_id")),Exists,Source,Error)) return false;
            if (Exists && !FOGIntelligenceOutcomeFeedback::ReadIssuedOutcome(Store,Source,Tick,Sponsor,Realized,Error)) return false;
            if (Realized && Sponsor==Id(State,TEXT("perspective_id"))) Item->SetObjectField(TEXT("issued_operation_result"),Realized);
        }
        if (!bWorldAuthor && PriorState->HasField(TEXT("personal_combat_cause")) && Id(PriorState,TEXT("source_event_id")).IsValid())
        {
            FOGWorldEvent Cause; bool Exists=false;
            if (!Store.TryReadWorldEvent(Id(PriorState,TEXT("source_event_id")),Exists,Cause,Error)) return false;
            if (Exists && Cause.WorldTick<=Tick && (Cause.EventType==TEXT("combat.turn_action_resolved") ||
                Cause.EventType==TEXT("combat.world_impact_resolved") || Cause.EventType==TEXT("combat.world_projectile_contact")))
            {
                FObject Body,Personal;
                if (!Parse(Cause.PayloadJson,Body,Error)) return false;
                if (OGCombatIntentKnowledge::ProjectParticipant(Cause,Body,Id(State,TEXT("perspective_id")),Personal))
                {
                    if (PriorState->HasField(TEXT("tactical_outcome_cause")) &&
                        !OGGroundedTurnPreference::ComparePersonal(Store,Cause,Body,Id(State,TEXT("perspective_id")),
                            Id(State,TEXT("thread_id")),Personal,Error)) return false;
                    Item->SetObjectField(TEXT("personal_combat_outcome"),Personal);
                }
            }
        }
        const TArray<TSharedPtr<FJsonValue>>* Applied=nullptr;
        if (PriorState->TryGetArrayField(TEXT("applied_node_receipts"),Applied))
        {
            const auto Perspective=Id(State,TEXT("perspective_id")),Thread=Id(State,TEXT("thread_id"));
            const auto SettlementId=Id(PriorState,TEXT("settlement_receipt_id"));
            bool Found=false; FOGWorldEvent Settlement; FObject Immutable;
            if (!SettlementId.IsValid() || !Store.TryReadWorldEvent(SettlementId,Found,Settlement,Error) ||
                !Found || Settlement.EventType!=TEXT("intelligence.plan_settled") || Settlement.PrimaryEntity!=Perspective ||
                Settlement.WorldTick>Tick || !Settlement.RelatedEntities.Contains(Prior) ||
                !Settlement.RelatedEntities.Contains(Thread) || !Parse(Settlement.PayloadJson,Immutable,Error) ||
                Canonical(Immutable)!=Canonical(PriorState))
            { if (Error.IsEmpty()) Error=TEXT("Prior intelligence settlement lost its exact immutable evidence."); return false; }
            TArray<TSharedPtr<FJsonValue>> Results;
            for (const auto& Value:*Applied)
            {
                if (RemainingNodes==0) { OutcomesComplete=false; break; }
                --RemainingNodes;
                FString Text; FGuid G; FObject Result;
                if (!Value || !Value->TryGetString(Text) || !FGuid::Parse(Text,G) ||
                    !FOGIntelligenceOutcomeFeedback::ProjectNode(Store,FOGEntityId(G),Prior,Thread,Perspective,
                        Tick,bWorldAuthor,RemainingEffects,&CurrentCause,Result,Error)) return false;
                if (Result->GetStringField(TEXT("accepted_tick"))!=LexToString(Settlement.WorldTick))
                { Error=TEXT("Prior effect receipt is not contemporaneous with its atomic settlement."); return false; }
                if (!Result->GetBoolField(TEXT("effect_coverage_complete"))) OutcomesComplete=false;
                Results.Add(MakeShared<FJsonValueObject>(Result));
            }
            Item->SetArrayField(TEXT("actual_operation_receipts"),Results);
            const FObject* Advice=nullptr;
            if (!bWorldAuthor && Immutable->TryGetObjectField(TEXT("reviewed_turn_step"),Advice) &&
                Id(*Advice,TEXT("participant_id"))==Perspective)
            {
                auto PriorChoice=MakeShared<FJsonObject>(); PriorChoice->Values=(*Advice)->Values;
                PriorChoice->SetBoolField(TEXT("execution_proven"),false);
                Item->SetObjectField(TEXT("conditional_turn_preference"),PriorChoice);
            }
        }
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
    Memory->SetBoolField(TEXT("actual_outcomes_complete"),OutcomesComplete && !Prior.IsValid());
    if (Prior.IsValid()) Memory->SetStringField(TEXT("earlier_job_id"),Prior.ToString());
    return true;
}
void EvaluationFeedback(const FObject& State,const FObject& Context,const FString& Grounding)
{
    // Private qualification and failed attempts belong to the exact grounded
    // snapshot. A new viewpoint or changed World must not inherit exclusions.
    FString Previous;
    if (!State->TryGetStringField(TEXT("grounding_stamp"),Previous) || Previous!=Grounding) return;
    for (const TCHAR* Name:{TEXT("last_evaluation"),TEXT("last_combat_inquiry"),TEXT("last_dispatch_inquiry"),
        TEXT("last_development_inquiry"),TEXT("last_domain_inquiry")})
    {
        const FObject* Feedback=nullptr; FString Stamp;
        if (State->TryGetObjectField(Name,Feedback) && (*Feedback)->TryGetStringField(TEXT("grounding_stamp"),Stamp) &&
            Stamp==Grounding) Context->SetObjectField(Name,*Feedback);
    }
    const TArray<TSharedPtr<FJsonValue>>* History=nullptr;
    if (State->TryGetArrayField(TEXT("inquiry_evidence"),History))
    {
        TArray<TSharedPtr<FJsonValue>> Current;
        for (const auto& Entry:*History)
        {
            const FObject* Feedback=nullptr; FString Stamp;
            if (Entry && Entry->TryGetObject(Feedback) && (*Feedback)->TryGetStringField(TEXT("grounding_stamp"),Stamp) &&
                Stamp==Grounding) Current.Add(Entry);
        }
        if (!Current.IsEmpty()) Context->SetArrayField(TEXT("inquiry_evidence"),Current);
    }
    if (State->TryGetArrayField(TEXT("declined_formal_candidates"),History))
        Context->SetArrayField(TEXT("declined_formal_candidates"),*History);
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
    // The source limits each count to an int32 grant. This exact integer form
    // lets the file-owned methods page the actual current inquiry frontier.
    Feedback->SetNumberField(TEXT("inquiry_index"),Count);
    Feedback->SetBoolField(TEXT("gameplay_applied"),false); Feedback->SetBoolField(TEXT("future_prediction"),false);
    Feedback->SetStringField(TEXT("native_capabilities_json"),Result.CapabilitiesJson);
    Feedback->SetStringField(TEXT("native_invocation_json"),Result.ReplyJson);
    Feedback->SetStringField(TEXT("source_revision"),P.Invocation.Source.Revision);
    State->SetObjectField(TEXT("last_")+Name+TEXT("_inquiry"),Feedback);
    TArray<TSharedPtr<FJsonValue>> EvidenceHistory; const TArray<TSharedPtr<FJsonValue>>* Previous=nullptr;
    if (State->TryGetArrayField(TEXT("inquiry_evidence"),Previous))
        for (const auto& Value:*Previous)
        {
            const FObject* Prior=nullptr; FString Grounding;
            if (Value && Value->TryGetObject(Prior) && (*Prior)->TryGetStringField(TEXT("grounding_stamp"),Grounding) && Grounding==P.GroundingStamp)
                EvidenceHistory.Add(Value);
        }
    EvidenceHistory.Add(MakeShared<FJsonValueObject>(Feedback)); State->SetArrayField(TEXT("inquiry_evidence"),EvidenceHistory);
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

bool OGPersonalAgency::CurrentSource(const FDocument& Settlement,FOGOptionalPackageHost* Host,bool& Current,FString& Error)
{
    Current=false;
    FString DefinitionId,Expected,Source,Fingerprint;
    const FDocument* Closure=nullptr;
    if (!Settlement || !Settlement->TryGetStringField(TEXT("definition_id"),DefinitionId) ||
        !Settlement->TryGetStringField(TEXT("definition_fingerprint"),Expected) ||
        !Settlement->TryGetObjectField(TEXT("definition_provenance"),Closure) || !Closure) return true;
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library?Cast<UOGIntelligenceDefinition>(Library->Resolve(
        UOGIntelligenceDefinition::DefinitionSystem(),FOGContentId(DefinitionId))):nullptr;
    // The optional source may have been retired or replaced. Its absence
    // cannot block the actor's existing independently executable policy.
    FString Unavailable;
    if (!Definition || !Definition->ValidateDefinition(Unavailable)) return true;
    if (!DefinitionSource(*Definition,Source,Fingerprint,Error)) return false;
    if (Fingerprint!=Expected) return true;
    auto Consumer=Library->AcquireConsumer(UOGIntelligenceDefinition::DefinitionSystem(),
        Definition->DefinitionId,Definition,Host,Unavailable);
    Current=Consumer && Consumer->ValidateResidency(Unavailable) && SameClosure(*Closure,*Consumer,Unavailable);
    return true;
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
    if (!D.FormalDecisionJson.IsEmpty())
    {
        FObject Policy; if (!Parse(D.FormalDecisionJson,Policy,Error)) return false;
        Out->SetObjectField(TEXT("formal_decision"),Policy);
    }
    auto OperativeRoles=MakeShared<FJsonObject>();
    for (const auto& Role:D.OperativeRoles)
    {
        auto R=MakeShared<FJsonObject>(); R->SetStringField(TEXT("namespace"),Role.Namespace);
        R->SetStringField(TEXT("revision"),Role.Revision); R->SetStringField(TEXT("operation"),Role.Operation);
        R->SetStringField(TEXT("interface"),Role.Interface);
        OperativeRoles->SetObjectField(Role.Role.ToString(),R);
    }
    Out->SetObjectField(TEXT("operative_roles"),OperativeRoles);
    auto WorkEnvelope=MakeShared<FJsonObject>();
    WorkEnvelope->SetNumberField(TEXT("maximum_plan_nodes"),D.MaximumPlanNodes);
    WorkEnvelope->SetNumberField(TEXT("maximum_continuity_entries"),D.MaximumContinuityEntries);
    WorkEnvelope->SetNumberField(TEXT("maximum_authorship_records"),D.MaximumAuthorshipRecords);
    WorkEnvelope->SetNumberField(TEXT("maximum_authorship_bytes"),D.MaximumAuthorshipBytes);
    Out->SetObjectField(TEXT("work_envelope"),WorkEnvelope);
    if (D.bAllowDomainInquiries)
    {
        auto Inquiry=MakeShared<FJsonObject>(); Inquiry->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-domain-inquiry.v1"));
        Inquiry->SetStringField(TEXT("kind"),TEXT("current_owned_concept_native_construction_qualification"));
        Inquiry->SetStringField(TEXT("candidate_shape"),TEXT("independent_operator_bindings_without_after"));
        Inquiry->SetBoolField(TEXT("acquisition_granted"),false); Inquiry->SetBoolField(TEXT("combat_outcome_prediction"),false);
        Inquiry->SetNumberField(TEXT("maximum_inquiries_per_context"),D.MaximumDomainInquiriesPerContext);
        Inquiry->SetNumberField(TEXT("maximum_candidates"),D.MaximumDomainCandidates);
        Inquiry->SetNumberField(TEXT("maximum_selected_inputs"),D.MaximumDomainSelectedInputs);
        Inquiry->SetNumberField(TEXT("maximum_evidence_bytes"),D.MaximumDomainEvidenceBytes);
        Out->SetObjectField(TEXT("domain_inquiry_contract"),Inquiry);
    }
    if (D.bAllowDevelopmentInquiries)
    {
        auto Inquiry=MakeShared<FJsonObject>(); Inquiry->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-development-inquiry.v1"));
        Inquiry->SetStringField(TEXT("kind"),TEXT("current_own_native_construction_qualification"));
        Inquiry->SetStringField(TEXT("candidate_shape"),TEXT("independent_operator_bindings_without_after"));
        Inquiry->SetBoolField(TEXT("acquisition_granted"),false); Inquiry->SetBoolField(TEXT("execution_boundary_evaluated"),false);
        Inquiry->SetNumberField(TEXT("maximum_inquiries_per_context"),D.MaximumDevelopmentInquiriesPerContext);
        Inquiry->SetNumberField(TEXT("maximum_candidates"),D.MaximumDevelopmentCandidates);
        Inquiry->SetNumberField(TEXT("maximum_selected_inputs"),D.MaximumDevelopmentSelectedInputs);
        Inquiry->SetNumberField(TEXT("maximum_evidence_bytes"),D.MaximumDevelopmentEvidenceBytes);
        Out->SetObjectField(TEXT("development_inquiry_contract"),Inquiry);
    }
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
    const bool IdentityEvent=Event.EventType==TEXT("content.canonical_identity_linked");
    const bool IdentityScope=D.Perspective==EOGIntelligencePerspective::WorldAuthor &&
        D.ContextContentSystems.Contains(TEXT("character_identity"));
    if ((IdentityEvent || Kind==TEXT("canonical_identity_link")) &&
        (!IdentityEvent || !IdentityScope || Event.PrimaryEntity!=Perspective || Kind!=TEXT("canonical_identity_link") ||
         D.Responsibility!=TEXT("independent_content") || !D.OwnStateFields.IsEmpty()))
    { Error=TEXT("A canonical mapping is input only to its own independent Character author."); return false; }
    FOGIdentityPerspective Identities(Store,Host,Tick);
    auto Own=MakeShared<FJsonObject>(); TArray<FName> Fields=D.OwnStateFields;
    Fields.Sort([](FName A,FName B){return A.LexicalLess(B);});
    for (FName Field:Fields) if (const auto* Value=Entity->Values.Find(Field.ToString())) Own->SetField(Field.ToString(),*Value);
    Out->SetObjectField(TEXT("own_state"),Own);
    FObject SemanticMemories;
    if (D.bIncludeOwnSemanticMemories)
    {
        if (!FOGIntelligenceMemoryContext::Project(Store,Perspective,Tick,D.MaximumOwnSemanticMemories,
            D.MaximumOwnSemanticMemoryBytes,SemanticMemories,Error)) return false;
        Out->SetObjectField(TEXT("own_semantic_memories"),SemanticMemories);
    }
    FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Perspective,Found,Presence,Error)) return false;
    if (Found)
    {
        if (Presence.UpdatedWorldTick>Tick) { Error=TEXT("Intelligence cannot inspect a future presence state."); return false; }
        Out->SetStringField(TEXT("location_id"),Presence.LocationId.ToString());
        Out->SetStringField(TEXT("presence_tick"),LexToString(Presence.UpdatedWorldTick));
        Out->SetStringField(TEXT("movement_context"),Presence.MovementContext.ToString());
    }
    if (EcologyPerspective::Handles(D,Event))
    {
        EcologyPerspective::FResolution Sites;
        if (!EcologyPerspective::Read(Store,Event,Tick,Sites,Error)) return false;
        const auto* Current=Sites.Find(Perspective);
        if (!Current)
        { Error=TEXT("The intelligence perspective no longer has its required canonical identity."); return false; }
        Out->SetStringField(TEXT("location_id"),Perspective.ToString());
        Out->SetArrayField(TEXT("affected_populations"),*Current);
    }
    TArray<FOGKnowledgeFactRecord> Facts;
    FOGEntityId ActionActor; FObject OwnResult;
    if (Event.EventType==TEXT("individual.objectives_admitted"))
    {
        if (!OGPersonalAgency::Enrollment(Store,D,Event,Tick,ActionActor,Error)) return false;
        if (ActionActor!=Perspective)
        { Error=TEXT("The individual has no actual perspective evidence for this cause."); return false; }
    }
    else if (UsesActionPrincipal(D,Event))
    {
        if (!ActionPrincipal(Store,Event,Tick,ActionActor,OwnResult,Error)) return false;
        if (ActionActor!=Perspective || (!D.PerspectiveEntities.IsEmpty() && !D.PerspectiveEntities.Contains(ActionActor)))
        { Error=TEXT("The individual has no actual perspective evidence for this cause."); return false; }
        if (D.Perspective==EOGIntelligencePerspective::Individual && D.Responsibility==TEXT("character_psychology"))
        {
            const auto Thread=Stable(TEXT("noworld:intelligence:thread:")+D.DefinitionId.ToString()+TEXT(":")+Perspective.ToString());
            if (!OGPersonalAgency::Compare(Store,Event,Perspective,Thread,Tick,OwnResult,Error)) return false;
        }
    }
    FObject Witnessed;
    if (D.Perspective==EOGIntelligencePerspective::Individual &&
        (Event.EventType==OGNarrative::NarrativeReceiptType || Event.EventType==TEXT("narrative.authored_choice_selected")))
    {
        if (!WitnessedDecision(Store,D,Event,Perspective,Tick,Witnessed,Error)) return false;
        if (!Witnessed)
        { Error=TEXT("The individual has no actual perspective evidence for this cause."); return false; }
    }
    FObject Personal;
    if (TacticalSettlement(D,Event) && !CombatPerspective(Store,Event,Perspective,Tick,Personal,Error)) return false;
    if (Personal && D.Responsibility==TEXT("combat_tactics") && Personal->HasField(TEXT("conditional_choice")))
    {
        const auto Thread=Stable(TEXT("noworld:intelligence:thread:")+D.DefinitionId.ToString()+TEXT(":")+Perspective.ToString());
        FObject Body;
        if (!Parse(Event.PayloadJson,Body,Error) ||
            !OGGroundedTurnPreference::ComparePersonal(Store,Event,Body,Perspective,Thread,Personal,Error)) return false;
    }
    FObject Realized; FOGEntityId Sponsor;
    if (IssuedOutcome(D,Event))
    {
        if (!FOGIntelligenceOutcomeFeedback::ReadIssuedOutcome(Store,Event,Tick,Sponsor,Realized,Error)) return false;
        if (Sponsor!=Perspective) Realized.Reset();
    }
    const bool Direct=Event.PrimaryEntity==Perspective || Realized || Personal || Witnessed || ActionActor==Perspective ||
        D.Perspective==EOGIntelligencePerspective::WorldAuthor;
    bool Truncated=false,Witness=false;
    TArray<FName> VisibleKeys=D.ContextFactKeys;
    if (D.Responsibility==TEXT("combat_tactics"))
        VisibleKeys.RemoveAll([&](FName Key){return D.CombatModelFactKeys.Contains(Key) || Key==TEXT("combat.model");});
    else if (!D.CombatModelFactKeys.Contains(TEXT("combat.model"))) VisibleKeys.Remove(TEXT("combat.model"));
    if (!VerifiedPerspectiveFacts(Store,Perspective,Tick,VisibleKeys,Direct?FOGEntityId():Event.EventId,
        D.MaximumContextFacts,Facts,Truncated,Witness,Error) ||
        !CurrentDecisionFact(Store,D,Event,Perspective,Tick,Facts,Truncated,Error)) return false;
    if (!Direct && !Witness)
    { Error=TEXT("The individual has no actual perspective evidence for this cause."); return false; }
    TArray<TSharedPtr<FJsonValue>> Known; TSet<FOGEntityId> Participants,OwnedManifestations,CommandedArmies; Participants.Add(Perspective);
    if (D.bIncludeOwnMilitaryContext)
    {
        if (D.Perspective!=EOGIntelligencePerspective::Individual || Kind!=TEXT("ruler"))
        { Error=TEXT("Only an individual Ruler can receive a commanded army projection."); return false; }
        TArray<FOGEntityId> Ids; FOGEntityId Next;
        const int32 Window=D.MaximumMilitaryArmiesExamined==MAX_int32?MAX_int32:D.MaximumMilitaryArmiesExamined+1;
        if (!Store.ListEntityIdsByKindPage(TEXT("army"),{},Window,Ids,Next,Error)) return false;
        int32 Examined=0; int64 Bytes=0; bool Complete=true;
        TArray<TSharedPtr<FJsonValue>> Rows;
        for (const auto& ArmyId:Ids)
        {
            if (Examined>=D.MaximumMilitaryArmiesExamined || Rows.Num()>=D.MaximumMilitaryArmies) { Complete=false; break; }
            ++Examined; FOGArmyRecord Army; FOGFactionRecord Faction; bool Exists=false;
            if (!Store.TryReadArmy(ArmyId,Exists,Army,Error)) return false;
            if (!Exists) continue;
            if (!Store.TryReadFaction(Army.FactionId,Exists,Faction,Error)) return false;
            if (!Exists || Faction.LeaderRulerId!=Perspective) continue;
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("army_id"),Army.ArmyId.ToString());
            Row->SetStringField(TEXT("faction_id"),Army.FactionId.ToString());
            Row->SetStringField(TEXT("location_id"),Army.LocationId.ToString());
            Row->SetStringField(TEXT("headcount_exact"),LexToString(Army.Headcount));
            Row->SetStringField(TEXT("state"),Army.State.ToString());
            TArray<TSharedPtr<FJsonValue>> Commanders;
            for (const auto& Commander:Army.CommanderEntityIds) Commanders.Add(MakeShared<FJsonValueString>(Commander.ToString()));
            Row->SetArrayField(TEXT("commander_ids"),Commanders);
            const int64 Size=FTCHARToUTF8(*Json(Row)).Length();
            if (Size>D.MaximumMilitaryEvidenceBytes-Bytes) { Complete=false; break; }
            Bytes+=Size; Rows.Add(MakeShared<FJsonValueObject>(Row));
            CommandedArmies.Add(ArmyId); Participants.Add(ArmyId);
        }
        if (Next.IsValid() && Examined>=D.MaximumMilitaryArmiesExamined) Complete=false;
        auto Projection=MakeShared<FJsonObject>();
        Projection->SetArrayField(TEXT("armies"),Rows); Projection->SetBoolField(TEXT("complete"),Complete);
        Out->SetObjectField(TEXT("commanded_military"),Projection);
    }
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
        // A current Dispatch contract can make a person selectable for
        // this inquiry; it never converts that person into an owned Copy.
        const TArray<TSharedPtr<FJsonValue>>* Contracts=nullptr;
        if (Roster->TryGetArrayField(TEXT("dispatch_contracts"),Contracts) && Contracts)
            for (const auto& Row:*Contracts)
            {
                if (!Row || Row->Type!=EJson::Object)
                { Error=TEXT("A retained Dispatch contract participant has no canonical identity."); return false; }
                const auto Person=Id(Row->AsObject(),TEXT("participant_id"));
                if (Person.IsValid()) Participants.Add(Person);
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
    for (const auto& Fact:Facts)
    {
        if (Fact.UpdatedWorldTick>Tick || Fact.LearnedWorldTick>Tick || Fact.OwnerEntityId!=Perspective) continue;
        if (!D.ContextFactKeys.Contains(Fact.FactKey)) continue;
        if (Known.Num()>=D.MaximumContextFacts) { Truncated=true; continue; }
        auto F=MakeShared<FJsonObject>(); F->SetStringField(TEXT("key"),Fact.FactKey.ToString());
        F->SetStringField(TEXT("subject"),Fact.SubjectEntityId.ToString());
        if (Fact.FactKey==TEXT("combat.model") || D.CombatModelFactKeys.Contains(Fact.FactKey))
        {
            // The retained observation binds the complete native checkpoint.
            // Neither RNG state nor an opaque replay blob is a planning input.
            if (D.Perspective!=EOGIntelligencePerspective::Individual || !D.CombatModelFactKeys.Contains(Fact.FactKey) ||
                (D.Responsibility==TEXT("combat_tactics") && Fact.SourceEventId!=Event.EventId)) continue;
            FObject Model; FString Schema,Fingerprint,Ignored;
            if (!Parse(Fact.ValueJson,Model,Ignored) || !Model->TryGetStringField(TEXT("schema"),Schema) ||
                Schema!=TEXT("noworld.known-combat-model.v1") || Id(Model,TEXT("battle_id"))!=Fact.SubjectEntityId) continue;
            if (!Hash(Canonical(Model),Fingerprint,Error)) return false;
            auto Typed=MakeShared<FJsonObject>();
            for (const TCHAR* Field:{TEXT("schema"),TEXT("battle_id"),TEXT("state"),TEXT("admitted_abilities"),TEXT("admitted_effects"),
                TEXT("admitted_resources"),TEXT("admitted_passives"),TEXT("frozen_skill_authority"),TEXT("frozen_rank_authority"),
                TEXT("owner_actions_exact"),TEXT("ability_ready_owner_actions_exact"),TEXT("owner_action_epochs_exact"),
                TEXT("passive_owner_activation_counts"),TEXT("rule_budgets"),TEXT("completed_skill_sequences_exact"),
                TEXT("integer_encoding"),TEXT("magnitude_encoding")})
                if (const auto* Value=Model->Values.Find(Field)) Typed->SetField(Field,*Value);
            auto Identity=MakeShared<FJsonObject>(); Identity->SetStringField(TEXT("model_fingerprint"),Fingerprint);
            F->SetStringField(TEXT("value_json"),Json(Identity));
            F->SetObjectField(TEXT("observed_mechanics"),Typed);
        }
        else if (OGNarrativeBelief::Statement(Fact.FactKey))
        {
            FObject Statement;
            if (!Parse(Fact.ValueJson,Statement,Error)) return false;
            OGNarrativeBelief::HideEditorialStatus(Fact.FactKey,Statement);
            F->SetStringField(TEXT("value_json"),Json(Statement));
        }
        else F->SetStringField(TEXT("value_json"),Fact.ValueJson);
        F->SetStringField(TEXT("belief"),Fact.BeliefState.ToString()); F->SetNumberField(TEXT("confidence_bps"),Fact.ConfidenceBps);
        F->SetStringField(TEXT("source_event"),Fact.SourceEventId.ToString()); F->SetStringField(TEXT("source_entity"),Fact.SourceEntityId.ToString());
        F->SetStringField(TEXT("learned_tick"),LexToString(Fact.LearnedWorldTick)); F->SetStringField(TEXT("updated_tick"),LexToString(Fact.UpdatedWorldTick));
        if (Fact.bHasEvidenceWorldTick) F->SetStringField(TEXT("evidence_tick"),LexToString(Fact.EvidenceWorldTick));
        Known.Add(MakeShared<FJsonValueObject>(F)); if (Fact.SubjectEntityId.IsValid()) Participants.Add(Fact.SubjectEntityId);
    }
    Out->SetArrayField(TEXT("knowledge"),Known); Out->SetBoolField(TEXT("context_complete"),!Truncated);
    auto Cause=MakeShared<FJsonObject>(); Cause->SetStringField(TEXT("event_id"),Event.EventId.ToString());
    Cause->SetStringField(TEXT("event_type"),Event.EventType.ToString()); Cause->SetStringField(TEXT("world_tick"),LexToString(Event.WorldTick));
    if (D.Perspective==EOGIntelligencePerspective::WorldAuthor)
    {
        bool PrivateDevelopment=false;
        if (IdentityEvent)
        {
            if (!Identities.ForLinkedEvent(Event,Cause,Error)) return false;
        }
        else if (OGIndividualObservation::IsDevelopmentRecord(Event.EventType))
        {
            FObject Raw,Public;
            if (!Parse(Event.PayloadJson,Raw,Error)) return false;
            PrivateDevelopment=OGIndividualObservation::LimitDevelopment(Event.EventType,Raw,Public);
            Cause->SetStringField(TEXT("canonical_payload_json"),PrivateDevelopment?Json(Public):Event.PayloadJson);
        }
        else if (Event.EventType==TEXT("object_action_applied") ||
            Event.PayloadJson.Contains(TEXT("participant_experience_seals"),ESearchCase::CaseSensitive))
        {
            FObject PublicAction;
            if (!Parse(Event.PayloadJson,PublicAction,Error)) return false;
            PublicAction->RemoveField(TEXT("participant_experience_seals"));
            PublicAction->RemoveField(TEXT("retained_health_share"));
            Cause->SetStringField(TEXT("canonical_payload_json"),Json(PublicAction));
        }
        else Cause->SetStringField(TEXT("canonical_payload_json"),Event.PayloadJson);
        if (Event.PrimaryEntity.IsValid()) Participants.Add(Event.PrimaryEntity);
        if (!PrivateDevelopment)
            for (const auto& Id:Event.RelatedEntities) if (Id.IsValid()) Participants.Add(Id);
    }
    else if (Witnessed) Cause->SetObjectField(TEXT("own_witnessed_facts"),Witnessed);
    else if (OwnResult) Cause->SetObjectField(TEXT("own_action_result"),OwnResult);
    else if (Personal) Cause->SetObjectField(TEXT("personal_combat_outcome"),Personal);
    else if (Realized) Cause->SetObjectField(TEXT("issued_operation_result"),Realized);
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
        FOGEntityId Next;
        const int32 Window=Scope.MaximumExamined==MAX_int32?MAX_int32:Scope.MaximumExamined+1;
        if (!Store.ListEntityIdsByKindPage(Scope.EntityKind,{},Window,Ids,Next,Error)) return false;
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
            bool Exists=false; FName Type; FString Text; int64 EntityRevision=0;
            if (!Store.TryReadEntity(Candidate,Exists,Type,Text,EntityRevision,Error)) return false;
            if (!Exists || Type!=Scope.EntityKind) continue;
            FObject Actual; if (!Parse(Text,Actual,Error)) return false;
            auto Item=MakeShared<FJsonObject>(); Item->SetStringField(TEXT("scope"),Scope.ScopeId.ToString());
            Item->SetStringField(TEXT("entity_id"),Candidate.ToString()); Item->SetStringField(TEXT("entity_kind"),Type.ToString());
            Item->SetStringField(TEXT("entity_revision"),LexToString(EntityRevision));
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
        if (IdentityScope && !Identities.ForParticipant(Id,Type,P,Error)) return false;
        People.Add(MakeShared<FJsonValueObject>(P));
    }
    Out->SetArrayField(TEXT("participants"),People);
    TArray<TSharedPtr<FJsonValue>> Content; bool ContentComplete=true;
    FOGIntelligenceContentAdmissionService Admission(Store,Host);
    TArray<FName> ContentSystems=D.ContextContentSystems;
    // A K07 revision is a reference change, never blanket admission of
    // somebody's installed content. Its exact prior coordinates are retained.
    if (IdentityEvent) ContentSystems.Reset();
    FOGEntityId ExactAdmission;
    // The global semantic integration responsibility runs on the actual
    // admission identity, not a fictional person or all installed characters.
    // Grant precisely the source in its own canonical availability cause.
    if (Kind==TEXT("intelligence_content_admission") && D.Perspective==EOGIntelligencePerspective::WorldAuthor &&
        D.Responsibility==TEXT("independent_content") && Event.EventType==TEXT("content.semantic_available") &&
        Event.PrimaryEntity==Perspective)
    {
        FObject Causal; FString System;
        if (!Parse(Event.PayloadJson,Causal,Error) || !Causal->TryGetStringField(TEXT("definition_system"),System) || System.IsEmpty())
        { if (Error.IsEmpty()) Error=TEXT("The semantic integration cause lacks its exact gameplay system."); return false; }
        ExactAdmission=Perspective; ContentSystems.AddUnique(FName(*System));
    }
    if (!Admission.Project(Perspective,D.Perspective==EOGIntelligencePerspective::WorldAuthor,ContentSystems,
        Tick,D.MaximumContextContent,Content,ContentComplete,Error,ContentConsumers,ExactAdmission,D.MaximumContextFacts,
        &D.ContextContentSystems)) return false;
    if (ExactAdmission.IsValid())
    {
        // A withdrawal or revision makes the earlier opportunity stale; never
        // silently substitute the new source into an old canonical cause.
        Content.RemoveAll([&](const auto& Value)
        { return Value->AsObject()->GetStringField(TEXT("availability_receipt_id"))!=Event.EventId.ToString(); });
        Out->SetBoolField(TEXT("causal_content_available"),!Content.IsEmpty());
    }
    Out->SetArrayField(TEXT("installed_content"),Content);
    Out->SetBoolField(TEXT("content_context_complete"),ContentComplete);
    FObject Learned;
    if (D.bIncludeOwnLearnedTechniques)
    {
        if (!FOGIntelligenceLearnedTechniqueContext::Project(Store,Host,Perspective,Tick,D.MaximumOwnTechniquesExamined,
            D.MaximumOwnTechniqueEvidenceBytes,Learned,Error)) return false;
        Out->SetObjectField(TEXT("own_learned_techniques"),Learned);
    }
    FObject Domains;
    if (D.bIncludeOwnedDomainConcepts)
    {
        if (!FOGIntelligenceDomainConceptContext::Project(Store,Host,Perspective,Tick,D.MaximumDomainCoresExamined,
            D.MaximumDomainConcepts,D.MaximumDomainContextBytes,Domains,Error)) return false;
        Out->SetObjectField(TEXT("owned_domain_concepts"),Domains);
    }
    TArray<TSharedPtr<FJsonValue>> Operations;
    TArray<OGKnownInvention::FBinding> Variants;
    if (!OGKnownInvention::Project(Store,D,Perspective,Tick,Content,Variants,Error)) return false;
    if (!OGKnownInvention::HasDiscoveryCause(D,Perspective,Event,Content,Variants))
    { Error=TEXT("The individual has no actual perspective evidence for this cause."); return false; }
    for (const auto& Variant:Variants)
    {
        const auto& Op=Variant.Source();
        auto O=MakeShared<FJsonObject>(); O->SetStringField(TEXT("id"),Op.OperatorId.ToString());
        if (Variant.Specialized)
        {
            O->SetStringField(TEXT("construction_admission_id"),Variant.Admission);
            O->SetStringField(TEXT("construction_actor_proof"),Variant.ActorProof);
            O->SetNumberField(TEXT("fixed_input_count"),Variant.FixedInputs);
        }
        const auto EligibleCore=[&](const FObject& Row)
        {
            return !Variant.IsConcept() || (Row->GetStringField(TEXT("profile_id"))==Variant.Profile &&
                Id(Row,TEXT("controller_id"))!=Variant.Local);
        };
        O->SetStringField(TEXT("meaning"),Op.Meaning.ToString()); O->SetBoolField(TEXT("repeatable"),Op.bRepeatable);
        TArray<TSharedPtr<FJsonValue>> Effects;
        for (const auto& Effect:Op.Effects) Effects.Add(MakeShared<FJsonValueString>(Effect.Kind.ToString()));
        O->SetArrayField(TEXT("effect_kinds"),Effects);
        auto InquiryBindings=MakeShared<FJsonObject>();
        if (Op.Effects.Num()==1)
        {
            FObject Payload;
            if (!Parse(Op.Effects[0].PayloadJson,Payload,Error)) return false;
            const auto Role=[&](const TCHAR* Field,const TCHAR* Prefix,FString& OutRole)
            {
                FString Value;
                if (!Payload->TryGetStringField(Field,Value) || !Value.StartsWith(Prefix)) return false;
                OutRole=Value.RightChop(FCString::Strlen(Prefix)); return !OutRole.IsEmpty();
            };
            FString ContentRole,SubjectRole,TerritoryRole,PartyRole;
            if (Op.Effects[0].Kind==TEXT("character_advancement") && Role(TEXT("definition_id"),TEXT("$content."),ContentRole) &&
                Role(TEXT("subject_id"),TEXT("$binding."),SubjectRole) && Op.ContentSlots.ContainsByPredicate([&](const auto& Slot)
                    {return Slot.Name.ToString()==ContentRole && Slot.DefinitionSystem==TEXT("character_advancement") && Slot.MinimumSelections==1 && Slot.MaximumSelections==1;}) &&
                Op.Slots.ContainsByPredicate([&](const auto& Slot){return Slot.Name.ToString()==SubjectRole;}))
            {
                auto Binding=MakeShared<FJsonObject>(); Binding->SetStringField(TEXT("content_slot"),ContentRole); Binding->SetStringField(TEXT("subject_slot"),SubjectRole);
                InquiryBindings->SetObjectField(TEXT("development"),Binding);
            }
            if (Op.Effects[0].Kind==TEXT("dispatch") && Role(TEXT("definition_id"),TEXT("$content."),ContentRole) &&
                Role(TEXT("territory_id"),TEXT("$binding."),TerritoryRole) && Role(TEXT("participants"),TEXT("$party."),PartyRole) &&
                Op.ContentSlots.ContainsByPredicate([&](const auto& Slot)
                    {return Slot.Name.ToString()==ContentRole && Slot.DefinitionSystem==TEXT("gathering_dispatch") && Slot.MinimumSelections==1 && Slot.MaximumSelections==1;}) &&
                Op.Slots.ContainsByPredicate([&](const auto& Slot){return Slot.Name.ToString()==TerritoryRole && Slot.EntityKind==TEXT("territory");}) &&
                Op.PartySlots.ContainsByPredicate([&](const auto& Slot){return Slot.Name.ToString()==PartyRole && Slot.bAllowOwnedManifestation;}))
            {
                auto Binding=MakeShared<FJsonObject>(); Binding->SetStringField(TEXT("content_slot"),ContentRole);
                Binding->SetStringField(TEXT("territory_slot"),TerritoryRole); Binding->SetStringField(TEXT("party_slot"),PartyRole);
                InquiryBindings->SetObjectField(TEXT("dispatch"),Binding);
            }
        }
        O->SetObjectField(TEXT("inquiry_bindings"),InquiryBindings);
        auto ParticipantsFor=[&](const FOGIntelligenceParticipantSlot& Slot,bool Party,TArray<TSharedPtr<FJsonValue>>& OutSlots)
        {
            auto S=MakeShared<FJsonObject>(); S->SetStringField(TEXT("name"),Slot.Name.ToString()); S->SetStringField(TEXT("kind"),Slot.EntityKind.ToString());
            TArray<TSharedPtr<FJsonValue>> Eligible;
            for (const auto& Person:People)
            {
                const auto P=Person->AsObject(); const auto Candidate=Id(P,TEXT("id"));
                if (P->GetStringField(TEXT("kind"))!=Slot.EntityKind.ToString()) continue;
                const bool Self=Candidate==Perspective && Slot.bAllowPerspective;
                // Controlled cores must be nominated by their exact current
                // operation profile, not merely mentioned by a known fact.
                if (Variant.Specialized && !Self) continue;
                bool KnownSlot=Slot.KnowledgeFactKeys.IsEmpty() && D.Perspective==EOGIntelligencePerspective::WorldAuthor;
                for (const auto& F:Known) if (F->AsObject()->GetStringField(TEXT("subject"))==Candidate.ToString() &&
                    Slot.KnowledgeFactKeys.Contains(FName(*F->AsObject()->GetStringField(TEXT("key"))))) KnownSlot=true;
                if (Slot.bAllowCommandedArmy ? CommandedArmies.Contains(Candidate) :
                    (Self || KnownSlot || (Slot.bAllowOwnedManifestation && OwnedManifestations.Contains(Candidate))))
                    Eligible.Add(MakeShared<FJsonValueString>(Candidate.ToString()));
            }
            if (Slot.bAllowOwnMemory)
            {
                if (!SemanticMemories) { Error=TEXT("A memory role lacks its actual private projection."); return false; }
                Eligible.Reset();
                for (const auto& Memory:SemanticMemories->GetArrayField(TEXT("entries")))
                    Eligible.Add(MakeShared<FJsonValueString>(Memory->AsObject()->GetStringField(TEXT("memory_id"))));
            }
            if (Slot.bAllowControlledCore)
            {
                if (!Domains) { Error=TEXT("The controlled Core role lacks its actual Domain authority context."); return false; }
                for (const auto& Core:Domains->GetArrayField(TEXT("cores")))
                {
                    if (!EligibleCore(Core->AsObject())) continue;
                    const FString CoreId=Core->AsObject()->GetStringField(TEXT("core_id"));
                    if (!Eligible.ContainsByPredicate([&](const auto& Value){return Value->AsString()==CoreId;})) Eligible.Add(MakeShared<FJsonValueString>(CoreId));
                }
            }
            S->SetArrayField(TEXT("candidates"),Eligible);
            if (Party)
            {
                S->SetNumberField(TEXT("minimum_selections"),Slot.MinimumSelections); S->SetNumberField(TEXT("maximum_selections"),Slot.MaximumSelections);
                S->SetBoolField(TEXT("allow_repeated_selections"),false); S->SetBoolField(TEXT("owned_manifestations"),Slot.bAllowOwnedManifestation);
                S->SetStringField(TEXT("binding_shape"),TEXT("ordered_distinct_participant_ids"));
                S->SetBoolField(TEXT("own_semantic_memories"),Slot.bAllowOwnMemory);
            }
            OutSlots.Add(MakeShared<FJsonValueObject>(S)); return true;
        };
        TArray<TSharedPtr<FJsonValue>> Slots,Parties;
        for (const auto& Slot:Op.Slots) if (!ParticipantsFor(Slot,false,Slots)) return false;
        for (const auto& Slot:Op.PartySlots) if (!ParticipantsFor(Slot,true,Parties)) return false;
        O->SetArrayField(TEXT("slots"),Slots); O->SetArrayField(TEXT("party_slots"),Parties);
        TArray<TSharedPtr<FJsonValue>> ContentSlots;
        for (const auto& Slot:Op.ContentSlots)
        {
            auto S=MakeShared<FJsonObject>(); S->SetStringField(TEXT("name"),Slot.Name.ToString());
            S->SetStringField(TEXT("definition_system"),Slot.DefinitionSystem.ToString());
            S->SetBoolField(TEXT("prospective_introduction"),Slot.bProspectiveIntroduction);
            S->SetNumberField(TEXT("minimum_selections"),Slot.MinimumSelections);
            S->SetNumberField(TEXT("maximum_selections"),Slot.MaximumSelections);
            S->SetBoolField(TEXT("allow_repeated_selections"),Slot.bAllowRepeatedSelections);
            S->SetStringField(TEXT("binding_shape"),Slot.MinimumSelections==1 && Slot.MaximumSelections==1?TEXT("admission_id"):TEXT("ordered_admission_ids"));
            TArray<TSharedPtr<FJsonValue>> Candidates,DevelopmentCandidates;
            for (const auto& Value:Content)
            {
                const auto Item=Value->AsObject();
                if ((Variant.Specialized && Item->GetStringField(TEXT("admission_id"))!=Variant.Admission) ||
                    Item->GetStringField(TEXT("definition_system"))!=Slot.DefinitionSystem.ToString() ||
                    (Slot.bFromCausalAdmissionOnly && (D.Perspective!=EOGIntelligencePerspective::WorldAuthor ||
                        Item->GetStringField(TEXT("availability_receipt_id"))!=Event.EventId.ToString()))) continue;
                bool Matches=true;
                for (FName Tag:Slot.RequiredSemanticTags)
                    if (!Item->GetArrayField(TEXT("semantic_tags")).ContainsByPredicate([&](const auto& T){return T->AsString()==Tag.ToString();})) Matches=false;
                if (Matches)
                {
                    // A discovered invention cannot be silently sent down
                    // the ordinary no-input advancement route instead.
                    if (!Variant.Specialized && Slot.DefinitionSystem==TEXT("character_advancement") &&
                        D.Responsibility==TEXT("power_development") && Op.TechniqueSlots.IsEmpty() &&
                        Item->GetObjectField(TEXT("meaning"))->HasField(TEXT("personal_construction"))) continue;
                    auto Candidate=MakeShared<FJsonValueString>(Item->GetStringField(TEXT("admission_id"))); Candidates.Add(Candidate);
                    if (D.bAllowDevelopmentInquiries && Slot.DefinitionSystem==TEXT("character_advancement"))
                    {
                        auto* Library=UOGDefinitionLibrary::Get(); const auto* Rule=Library?Cast<UOGCharacterAdvancementDefinition>(
                            Library->Resolve(Slot.DefinitionSystem,FOGContentId(Item->GetStringField(TEXT("definition_id"))))):nullptr;
                        // Only the existing inquiry-supported mechanism is
                        // exposed, never hidden conditions or unearned output.
                        if (Rule && !Rule->Operations.IsEmpty() && !Rule->Operations.ContainsByPredicate(
                            [](const auto& Operation){return Operation.Kind!=EOGCharacterAdvancementOperation::SkillInvention;})) DevelopmentCandidates.Add(Candidate);
                    }
                }
            }
            S->SetArrayField(TEXT("development_inquiry_candidates"),DevelopmentCandidates);
            S->SetArrayField(TEXT("candidates"),Candidates); ContentSlots.Add(MakeShared<FJsonValueObject>(S));
        }
        O->SetArrayField(TEXT("content_slots"),ContentSlots);
        TArray<TSharedPtr<FJsonValue>> TechniqueSlots;
        for (const auto& Slot:Op.TechniqueSlots)
        {
            if (!Learned) { Error=TEXT("The technique role has no current self-owned learned projection."); return false; }
            auto S=MakeShared<FJsonObject>(); S->SetStringField(TEXT("name"),Slot.Name.ToString());
            S->SetStringField(TEXT("owner_id"),Perspective.ToString()); S->SetStringField(TEXT("binding_shape"),TEXT("ordered_learned_skill_ids"));
            S->SetNumberField(TEXT("minimum_selections"),Slot.MinimumSelections); S->SetNumberField(TEXT("maximum_selections"),Slot.MaximumSelections);
            S->SetBoolField(TEXT("allow_repeated_selections"),Slot.bAllowRepeatedSelections);
            TArray<TSharedPtr<FJsonValue>> Candidates;
            for (const auto& Value:Learned->GetArrayField(TEXT("entries")))
            {
                const auto Item=Value->AsObject(); const FOGContentId Skill(Item->GetStringField(TEXT("skill_id")));
                const FName Role(*Item->GetStringField(TEXT("role")));
                if ((!Slot.NativeRoles.IsEmpty() && !Slot.NativeRoles.Contains(Role)) ||
                    (!Slot.AllowedSkills.IsEmpty() && !Slot.AllowedSkills.Contains(Skill))) continue;
                Candidates.Add(MakeShared<FJsonValueString>(Skill.ToString()));
            }
            S->SetArrayField(TEXT("candidates"),Candidates); TechniqueSlots.Add(MakeShared<FJsonValueObject>(S));
        }
        O->SetArrayField(TEXT("technique_slots"),TechniqueSlots);
        TArray<TSharedPtr<FJsonValue>> ConceptSlots;
        for (const auto& Slot:Op.ConceptSlots)
        {
            if (!Domains) { Error=TEXT("The Concept role lacks its actual current controlled Core projection."); return false; }
            auto S=MakeShared<FJsonObject>(); S->SetStringField(TEXT("name"),Slot.Name.ToString());
            S->SetStringField(TEXT("core_slot"),Slot.CoreSlot.ToString()); S->SetStringField(TEXT("binding_shape"),TEXT("ordered_owned_concept_ids"));
            S->SetNumberField(TEXT("minimum_selections"),Slot.MinimumSelections); S->SetNumberField(TEXT("maximum_selections"),Slot.MaximumSelections);
            auto Candidates=MakeShared<FJsonObject>();
            for (const auto& Value:Domains->GetArrayField(TEXT("cores")))
            {
                const auto Core=Value->AsObject(); TArray<TSharedPtr<FJsonValue>> Concepts;
                if (!EligibleCore(Core)) continue;
                for (const auto& Part:Core->GetArrayField(TEXT("concepts")))
                {
                    const FOGContentId Id(Part->AsObject()->GetStringField(TEXT("concept_id")));
                    if (Slot.AllowedConcepts.IsEmpty() || Slot.AllowedConcepts.Contains(Id)) Concepts.Add(MakeShared<FJsonValueString>(Id.ToString()));
                }
                Candidates->SetArrayField(Core->GetStringField(TEXT("core_id")),Concepts);
            }
            S->SetObjectField(TEXT("candidates_by_core"),Candidates); ConceptSlots.Add(MakeShared<FJsonValueObject>(S));
        }
        O->SetArrayField(TEXT("concept_slots"),ConceptSlots); Operations.Add(MakeShared<FJsonValueObject>(O));
    }
    Out->SetArrayField(TEXT("operators"),Operations); return true;
}

bool FOGIntelligenceService::Observe(UOGIntelligenceDefinition& D,const FOGWorldEvent& Event,
    const FOGEntityId& Perspective,int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive()) { Error=TEXT("Intelligence observation requires canonical transaction ownership."); return false; }
    // Combat development alone consumes this sealed participant ledger.
    // Actual public actions and personally grounded results remain distinct.
    // Withdrawal diagnostics are for the dispatch owner, not an authoring cause.
    if (Event.EventType==TEXT("combat.personal_experience") || Event.EventType==TEXT("dispatch.withdrawal_started")) return true;
    const auto Job=Stable(TEXT("noworld:intelligence:job:")+D.DefinitionId.ToString()+TEXT(":")+Perspective.ToString()+TEXT(":")+Event.EventId.ToString());
    bool Found=false; FObject State;
    if (!Read(Store,Job,TEXT("intelligence_job"),State,Error,&Found)) return false;
    if (Found) return true;
    FObject SourcePayload;
    if (Parse(Event.PayloadJson,SourcePayload,Error))
    {
        FString Producer;
        if (SourcePayload->TryGetStringField(TEXT("intelligence_definition_id"),Producer) && Producer==D.DefinitionId.ToString()) return true;
        if (Event.EventType==TEXT("knowledge.belief_resolved") && D.Responsibility!=TEXT("combat_tactics"))
        {
            const FObject* Proof=nullptr; FString Key;
            if (SourcePayload->TryGetObjectField(TEXT("knowledge_fact"),Proof) && Proof &&
                (*Proof)->TryGetStringField(TEXT("fact_key"),Key) && Key.Equals(TEXT("combat.model"),ESearchCase::IgnoreCase))
                return true; // a private combat checkpoint is not an authorial or psychology trigger
        }
        if (D.Responsibility==TEXT("combat_tactics") && Event.EventType==TEXT("knowledge.belief_resolved"))
        {
            const FObject* Proof=nullptr; FString Key; bool Accessible=false;
            if (D.Perspective!=EOGIntelligencePerspective::Individual || Event.PrimaryEntity!=Perspective ||
                !SourcePayload->TryGetObjectField(TEXT("knowledge_fact"),Proof) || !Proof ||
                !(*Proof)->TryGetStringField(TEXT("fact_key"),Key) || Key.IsEmpty() || Key.Len()>=NAME_SIZE ||
                !D.CombatModelFactKeys.Contains(FName(*Key)) || !(*Proof)->TryGetBoolField(TEXT("accessible"),Accessible) ||
                !Accessible || Id(*Proof,TEXT("owner_id"))!=Perspective) return true;
        }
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
    if (TacticalSettlement(D,Event))
    {
        State->SetBoolField(TEXT("personal_combat_cause"),true);
        if (D.Responsibility==TEXT("combat_tactics")) State->SetBoolField(TEXT("tactical_outcome_cause"),true);
    }
    if (D.Perspective==EOGIntelligencePerspective::Individual && D.Responsibility==TEXT("character_psychology") &&
        UsesActionPrincipal(D,Event)) State->SetBoolField(TEXT("personal_action_cause"),true);
    if (IssuedOutcome(D,Event)) State->SetBoolField(TEXT("issued_operation_cause"),true);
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
            if (!Definition) continue;
            const bool LegacySemanticSubscription=Event.EventType==TEXT("content.semantic_available") &&
                Definition->ObservedEventTypes.Contains(TEXT("content.source_admitted"));
            if (!Definition->ObservedEventTypes.Contains(Event.EventType) && !LegacySemanticSubscription) continue;
            if (!Definition->ValidateDefinition(Error)) return false;
            TArray<FOGEntityId> Perspectives=Definition->PerspectiveEntities;
            if (Event.EventType==TEXT("world.settlement_site_built") || Event.EventType==TEXT("civilization.settlement_admitted") ||
                Event.EventType==TEXT("civilization.workforce_changed") || Event.EventType==TEXT("world.site_ground_changed") || Event.EventType==TEXT("world.site_environment_changed"))
            {
                // Settlement creation, reflow, admission and staffing are
                // distinct causes. None of these receipts is personal sight.
                FObject Site;
                if (Definition->Perspective!=EOGIntelligencePerspective::WorldAuthor ||
                    Definition->PerspectiveEntityKind!=TEXT("location") || !Event.PrimaryEntity.IsValid() ||
                    (!Perspectives.IsEmpty() && !Perspectives.Contains(Event.PrimaryEntity))) continue;
                if (!Parse(Event.PayloadJson,Site,Error)) return false;
                if (Id(Site,TEXT("location_id"))!=Event.PrimaryEntity) continue;
                Perspectives={Event.PrimaryEntity};
            }
            else if (Definition->Perspective==EOGIntelligencePerspective::Individual &&
                (Event.EventType==OGNarrative::NarrativeReceiptType || Event.EventType==TEXT("narrative.authored_choice_selected")))
            {
                if (Definition->Responsibility!=TEXT("character_psychology") ||
                    Event.EventType!=OGNarrative::NarrativeReceiptType) continue;
                FObject Body,Personal;
                if (!Parse(Event.PayloadJson,Body,Error)) return false;
                const FObject* Context=nullptr;
                if (!Body->TryGetObjectField(TEXT("execution_context"),Context) || !Context) continue;
                const auto Subject=Id(*Context,TEXT("subject_id"));
                if (!Subject.IsValid() || (!Perspectives.IsEmpty() && !Perspectives.Contains(Subject)) ||
                    !OGIndividualObservation::Project(Event,Subject,Body,Personal)) continue;
                Perspectives={Subject};
            }
            else if (Event.EventType==TEXT("individual.objectives_admitted"))
            {
                FOGEntityId Person;
                if (!OGPersonalAgency::Enrollment(Store,*Definition,Event,Tick,Person,Error)) return false;
                if (!Person.IsValid()) continue;
                Perspectives={Person};
            }
            else if (UsesActionPrincipal(*Definition,Event))
            {
                FOGEntityId Actor; FObject Feedback;
                if (!ActionPrincipal(Store,Event,Tick,Actor,Feedback,Error)) return false;
                if (!Actor.IsValid() || (!Perspectives.IsEmpty() && !Perspectives.Contains(Actor))) continue;
                Perspectives={Actor};
            }
            else if (EcologyPerspective::Handles(*Definition,Event))
            {
                EcologyPerspective::FResolution Sites;
                if (!EcologyPerspective::Read(Store,Event,Tick,Sites,Error)) return false;
                if (Perspectives.IsEmpty()) Sites.GetKeys(Perspectives);
                else Perspectives.RemoveAll([&](const auto& Site){return !Sites.Contains(Site);});
                Perspectives.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
            }
            else if (IssuedOutcome(*Definition,Event))
            {
                FOGEntityId Sponsor;
                if (!FOGIntelligenceOutcomeFeedback::AddressIssuedOutcome(Store,Event,Tick,Sponsor,Error)) return false;
                if (!Sponsor.IsValid() || (!Perspectives.IsEmpty() && !Perspectives.Contains(Sponsor))) continue;
                Perspectives={Sponsor};
            }
            else if (Perspectives.IsEmpty() && TacticalSettlement(*Definition,Event))
            {
                FObject Body; if (!Parse(Event.PayloadJson,Body,Error)) return false;
                OGCombatIntentKnowledge::CollectParticipants(Event,Body,Perspectives);
            }
            else if (Perspectives.IsEmpty() && Event.PrimaryEntity.IsValid()) Perspectives.Add(Event.PrimaryEntity);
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

bool FOGIntelligenceService::ListPendingPage(const FOGEntityId& After,int32 MaximumExamined,
    TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error,TMap<FOGEntityId,FOGIntelligenceJobHint>* Hints) const
{
    if (Hints) Hints->Reset();
    Out.Reset(); Next={}; TArray<FOGEntityId> Ids;
    if (!Store.ListEntityIdsByKindPage(TEXT("intelligence_job"),After,MaximumExamined,Ids,Next,Error)) return false;
    for (const auto& Job:Ids)
    {
        FObject State; if (!Read(Store,Job,TEXT("intelligence_job"),State,Error)) return false;
        if (Terminal(State)) continue;
        Out.Add(Job);
        if (Hints) Hints->Add(Job,FOGIntelligenceJobHint{Id(State,TEXT("perspective_id")),Id(State,TEXT("thread_id"))});
    }
    return true;
}

bool FOGIntelligenceService::Prepare(const FOGEntityId& Job,int64 Tick,int64 ProcessMemoryBytes,
    FOGIntelligencePreparedJob& Out,FString& Error,EOGIntelligenceWait* Wait)
{
    if (Wait) *Wait=EOGIntelligenceWait::Context;
    Out={}; FObject State;
    if (!Read(Store,Job,TEXT("intelligence_job"),State,Error)) return false;
    if (Terminal(State)) { if (Wait) *Wait=EOGIntelligenceWait::Terminal; return false; }
    auto* Library=UOGDefinitionLibrary::Get(); FString DefinitionId,Expected;
    if (!State->TryGetStringField(TEXT("definition_id"),DefinitionId) || !State->TryGetStringField(TEXT("definition_fingerprint"),Expected)) return false;
    auto* Definition=Library?Cast<UOGIntelligenceDefinition>(Library->Resolve(UOGIntelligenceDefinition::DefinitionSystem(),FOGContentId(DefinitionId))):nullptr;
    FString Source,Actual;
    if (!Definition || !Definition->ValidateDefinition(Error) || !DefinitionSource(*Definition,Source,Actual,Error) || Actual!=Expected)
    {
        if (Wait) *Wait=EOGIntelligenceWait::Source;
        if (Error.IsEmpty()) Error=TEXT("The intelligence job is waiting for its exact historical definition revision.");
        return false;
    }
    // This path cannot invoke or settle. Keep its original pending record and
    // wait for actual new source availability instead of repeatedly rebuilding
    // private snapshots and launching workers that can only report absence.
    if (Wait && Definition->DeterministicFallback.IsEmpty() &&
        (Definition->ExportedOperation.IsEmpty() || !FOGAsterionNativeHost::IsBundled()))
    {
        *Wait=EOGIntelligenceWait::Source;
        Error=TEXT("This responsibility is waiting for an operational intelligence package.");
        return false;
    }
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
    FObject Memory; if (!ThreadMemory(Store,State,Definition->MaximumMemoryJobs,Tick,
        Definition->Perspective==EOGIntelligencePerspective::WorldAuthor,Cause,Memory,Error)) return false;
    Snapshot->SetObjectField(TEXT("thread_memory"),Memory);
    if (!OGPersonalAgency::Project(Store,*Definition,Out.PerspectiveId,Tick,Host,Snapshot,Error)) return false;
    auto MemoryContext=RuleContext(Out.PerspectiveId,Cause,Tick,Snapshot); MemoryContext.PackageHost=Host;
    FOGIntelligenceContinuityService Continuity(Store); FObject Notes;
    if (!Continuity.Project(*Definition,Out.DefinitionFingerprint,Out.ThreadId,MemoryContext,Notes,Error)) return false;
    Snapshot->SetObjectField(TEXT("continuity_memory"),Notes);
    if (!Definition->AuthorshipRules.IsEmpty())
    {
        FObject Narrative;
        if (!FOGNarrativeAuthorshipService(Store,Host).Project(*Definition,Out.PerspectiveId,Out.ThreadId,MemoryContext,Narrative,Error)) return false;
        Snapshot->SetObjectField(TEXT("authorship_memory"),Narrative);
    }
    if (!Hash(Canonical(Snapshot),Out.GroundingStamp,Error)) return false;
    EvaluationFeedback(State,Snapshot,Out.GroundingStamp);
    if (!Hash(Canonical(Snapshot),Out.ContextStamp,Error)) return false;
    Snapshot->SetStringField(TEXT("context_stamp"),Out.ContextStamp); Snapshot->SetStringField(TEXT("job_id"),Job.ToString());
    Snapshot->SetStringField(TEXT("grounding_stamp"),Out.GroundingStamp);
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
    {
        // The inquiry receipts remain in canonical history. Discard only the
        // live projection so an A -> B -> A transition cannot revive spent
        // inquiry indices, failed alternatives or a stale worker response.
        for (const TCHAR* Key:{TEXT("declined_formal_candidates"),TEXT("last_evaluation"),TEXT("inquiry_evidence"),
            TEXT("last_combat_inquiry"),TEXT("last_dispatch_inquiry"),TEXT("last_development_inquiry"),TEXT("last_domain_inquiry")})
            State->RemoveField(Key);
        State->SetStringField(TEXT("replan_count"),TEXT("0")); State->SetStringField(TEXT("combat_inquiry_count"),TEXT("0"));
        State->SetStringField(TEXT("dispatch_inquiry_count"),TEXT("0")); State->SetStringField(TEXT("development_inquiry_count"),TEXT("0"));
        State->SetStringField(TEXT("domain_inquiry_count"),TEXT("0")); }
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
    OGKnownInvention::FBinding Invention;
    TMap<FName,FOGEntityId> Bindings;
    TMap<FName,TArray<FOGEntityId>> PartyBindings;
    TMap<FName,TArray<FOGEntityId>> ContentBindings;
    TMap<FName,TArray<FOGContentId>> TechniqueBindings;
    TMap<FName,TArray<FOGContentId>> ConceptBindings;
    TArray<FString> After;
};
bool Token(const FString& Text)
{
    if (Text.IsEmpty() || Text.Len()>128) return false;
    for (TCHAR C:Text) if (!FChar::IsAlnum(C) && C!='_' && C!='-' && C!='.') return false;
    return true;
}
bool OperandSelection(const FObject& Object,FName Name,int32 Minimum,int32 Maximum,bool Repeated,bool Array,
    TArray<FString>& Out,FString& Error)
{
    Out.Reset(); const auto* Value=Object?Object->Values.Find(Name.ToString()):nullptr;
    if (!Value || !*Value) { Error=TEXT("The proposal omitted a declared source operand role."); return false; }
    if (Array)
    {
        const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
        if (!(*Value)->TryGetArray(Values) || Values->Num()<Minimum || Values->Num()>Maximum)
        { Error=TEXT("An ordered source selection is outside its installed role cardinality."); return false; }
        for (const auto& Entry:*Values)
        {
            FString Id;
            if (!Entry || !Entry->TryGetString(Id) || (!Repeated && Out.Contains(Id)))
            { Error=TEXT("An ordered source selection requires exact identities and explicit permission for repetition."); return false; }
            Out.Add(Id);
        }
    }
    else
    {
        FString Id;
        if (!(*Value)->TryGetString(Id) || Minimum!=1 || Maximum!=1)
        { Error=TEXT("A scalar source operand must select exactly one actual identity."); return false; }
        Out.Add(Id);
    }
    return true;
}
bool Plan(const FObject& Proposal,const UOGIntelligenceDefinition& D,const FObject& Context,
    TArray<FPlanNode>& OrderedPlan,FString& Error)
{
    OrderedPlan.Reset();
    if (!Keys(Proposal,{TEXT("schema"),TEXT("job_id"),TEXT("context_stamp"),TEXT("nodes"),TEXT("reason"),TEXT("uncertainties"),TEXT("continuity"),TEXT("authorship"),TEXT("formal_evidence"),TEXT("turn_preference"),TEXT("personal_intent"),TEXT("construction_review")},Error)) return false;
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
        if (!Keys(Row,{TEXT("id"),TEXT("operator"),TEXT("bindings"),TEXT("party_bindings"),TEXT("content_bindings"),TEXT("technique_bindings"),TEXT("concept_bindings"),TEXT("after")},Error) ||
            !Row->TryGetStringField(TEXT("id"),Node.Id) || !Token(Node.Id) || Nodes.Contains(Node.Id) ||
            !Row->TryGetStringField(TEXT("operator"),Op))
        { if (Error.IsEmpty()) Error=TEXT("The proposed plan has an invalid or repeated node identity."); return false; }
        Node.Operator=D.Operators.FindByPredicate([&](const auto& O){return O.OperatorId==FName(*Op);});
        if (!Node.Operator || (!Node.Operator->bRepeatable && UsedOperators.Contains(Node.Operator->OperatorId)))
        { Error=TEXT("The proposed operation is unsupported or repeated without authored authority."); return false; }
        UsedOperators.Add(Node.Operator->OperatorId);
        if (!OGKnownInvention::Select(D,*Node.Operator,Context,Row,Node.Invention,Error)) return false;
        Node.Operator=&Node.Invention.Source();
        const FObject* Bindings=nullptr;
        if (!Row->TryGetObjectField(TEXT("bindings"),Bindings) || (*Bindings)->Values.Num()!=Node.Operator->Slots.Num())
        { Error=TEXT("The proposed operation does not bind exactly its declared participant roles."); return false; }
        const auto* Operation=Available.FindByPredicate([&](const auto& O)
        {
            FString Admission;
            O->AsObject()->TryGetStringField(TEXT("construction_admission_id"),Admission);
            return O->AsObject()->GetStringField(TEXT("id"))==Op && Admission==Node.Invention.Admission;
        });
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
        const FObject* PartyBindings=nullptr; const bool HasParties=Row->TryGetObjectField(TEXT("party_bindings"),PartyBindings);
        if ((Row->HasField(TEXT("party_bindings")) && !HasParties) || (!HasParties && !Node.Operator->PartySlots.IsEmpty()) ||
            (HasParties && (*PartyBindings)->Values.Num()!=Node.Operator->PartySlots.Num()))
        { Error=TEXT("The proposed operation must retain exactly its declared participant sequences."); return false; }
        for (const auto& Slot:Node.Operator->PartySlots)
        {
            TArray<FString> Selected;
            if (!OperandSelection(*PartyBindings,Slot.Name,Slot.MinimumSelections,Slot.MaximumSelections,false,true,Selected,Error)) return false;
            const auto& Slots=(*Operation)->AsObject()->GetArrayField(TEXT("party_slots"));
            const auto* Allowed=Slots.FindByPredicate([&](const auto& S){return S->AsObject()->GetStringField(TEXT("name"))==Slot.Name.ToString();});
            if (!Allowed) return false;
            TArray<FOGEntityId> Ids;
            for (const auto& Text:Selected)
            {
                FGuid Guid;
                if (!FGuid::Parse(Text,Guid) || !Guid.IsValid() || !(*Allowed)->AsObject()->GetArrayField(TEXT("candidates")).ContainsByPredicate(
                    [&](const auto& Candidate){return Candidate->AsString()==Text;}))
                { Error=TEXT("A selected participant is outside the actual ordered party authority."); return false; }
                Ids.Add(FOGEntityId(Guid));
            }
            Node.PartyBindings.Add(Slot.Name,MoveTemp(Ids));
        }
        const FObject* ContentBindings=nullptr;
        const bool HasContentBindings=Row->TryGetObjectField(TEXT("content_bindings"),ContentBindings);
        if ((Row->HasField(TEXT("content_bindings")) && !HasContentBindings) ||
            (!HasContentBindings && !Node.Operator->ContentSlots.IsEmpty()) ||
            (HasContentBindings && (*ContentBindings)->Values.Num()!=Node.Operator->ContentSlots.Num()))
        { Error=TEXT("The proposed operation must select exactly its declared installed content roles."); return false; }
        for (const auto& Slot:Node.Operator->ContentSlots)
        {
            TArray<FString> Selected;
            if (!OperandSelection(*ContentBindings,Slot.Name,Slot.MinimumSelections,Slot.MaximumSelections,Slot.bAllowRepeatedSelections,
                Slot.MinimumSelections!=1 || Slot.MaximumSelections!=1,Selected,Error)) return false;
            const auto& Slots=(*Operation)->AsObject()->GetArrayField(TEXT("content_slots"));
            const auto* Allowed=Slots.FindByPredicate([&](const auto& S){return S->AsObject()->GetStringField(TEXT("name"))==Slot.Name.ToString();});
            if (!Allowed) return false;
            TArray<FOGEntityId> Ids;
            for (const auto& Selection:Selected)
            {
                if (!(*Allowed)->AsObject()->GetArrayField(TEXT("candidates")).ContainsByPredicate([&](const auto& C){return C->AsString()==Selection;}))
                { Error=TEXT("The proposal selected content outside its actual semantic admission and perspective."); return false; }
                FGuid Guid; if (!FGuid::Parse(Selection,Guid) || !Guid.IsValid()) return false;
                Ids.Add(FOGEntityId(Guid));
            }
            Node.ContentBindings.Add(Slot.Name,MoveTemp(Ids));
        }
        const FObject* TechniqueBindings=nullptr;
        const bool HasTechniques=Row->TryGetObjectField(TEXT("technique_bindings"),TechniqueBindings);
        if ((Row->HasField(TEXT("technique_bindings")) && !HasTechniques) ||
            (!HasTechniques && !Node.Operator->TechniqueSlots.IsEmpty()) ||
            (HasTechniques && (*TechniqueBindings)->Values.Num()!=Node.Operator->TechniqueSlots.Num()))
        { Error=TEXT("The proposed operation must bind exactly its source-declared learned technique roles."); return false; }
        for (const auto& Slot:Node.Operator->TechniqueSlots)
        {
            TArray<FString> Selected;
            if (!OperandSelection(*TechniqueBindings,Slot.Name,Slot.MinimumSelections,Slot.MaximumSelections,
                Slot.bAllowRepeatedSelections,true,Selected,Error)) return false;
            const auto& Slots=(*Operation)->AsObject()->GetArrayField(TEXT("technique_slots"));
            const auto* Allowed=Slots.FindByPredicate([&](const auto& S){return S->AsObject()->GetStringField(TEXT("name"))==Slot.Name.ToString();});
            if (!Allowed) return false;
            TArray<FOGContentId> Ids;
            for (const auto& Selection:Selected)
            {
                if (!FOGContentId(Selection).IsValid() || !(*Allowed)->AsObject()->GetArrayField(TEXT("candidates")).ContainsByPredicate(
                    [&](const auto& C){return C->AsString()==Selection;}))
                { Error=TEXT("A proposed learned input is outside this perspective's actual earned technique authority."); return false; }
                Ids.Add(FOGContentId(Selection));
            }
            Node.TechniqueBindings.Add(Slot.Name,MoveTemp(Ids));
        }
        const FObject* ConceptBindings=nullptr; const bool HasConcepts=Row->TryGetObjectField(TEXT("concept_bindings"),ConceptBindings);
        if ((Row->HasField(TEXT("concept_bindings")) && !HasConcepts) || (!HasConcepts && !Node.Operator->ConceptSlots.IsEmpty()) ||
            (HasConcepts && (*ConceptBindings)->Values.Num()!=Node.Operator->ConceptSlots.Num()))
        { Error=TEXT("The proposed operation must bind exactly its source-declared owned Concept roles."); return false; }
        for (const auto& Slot:Node.Operator->ConceptSlots)
        {
            const auto* Core=Node.Bindings.Find(Slot.CoreSlot); TArray<FString> Selected;
            if (!Core || !OperandSelection(*ConceptBindings,Slot.Name,Slot.MinimumSelections,Slot.MaximumSelections,false,true,Selected,Error)) return false;
            const auto& Slots=(*Operation)->AsObject()->GetArrayField(TEXT("concept_slots"));
            const auto* Allowed=Slots.FindByPredicate([&](const auto& S){return S->AsObject()->GetStringField(TEXT("name"))==Slot.Name.ToString();});
            const TArray<TSharedPtr<FJsonValue>>* Candidates=nullptr;
            if (!Allowed || !(*Allowed)->AsObject()->GetObjectField(TEXT("candidates_by_core"))->TryGetArrayField(Core->ToString(),Candidates))
            { Error=TEXT("The selected Core is outside this perspective's current Concept authority."); return false; }
            TArray<FOGContentId> Ids;
            for (const auto& Selection:Selected)
            {
                if (!FOGContentId(Selection).IsValid() || !Candidates->ContainsByPredicate([&](const auto& Value){return Value->AsString()==Selection;}))
                { Error=TEXT("The selected Concept is outside the actual bound Core and source role."); return false; }
                Ids.Add(FOGContentId(Selection));
            }
            Node.ConceptBindings.Add(Slot.Name,MoveTemp(Ids));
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
bool SameValue(const TSharedPtr<FJsonValue>& A,const TSharedPtr<FJsonValue>& B)
{
    auto Left=MakeShared<FJsonObject>(); auto Right=MakeShared<FJsonObject>();
    Left->SetField(TEXT("value"),A); Right->SetField(TEXT("value"),B); return Canonical(Left)==Canonical(Right);
}
bool FormalCriterion(const FObject& Evidence,const FObject& Criterion)
{
    const auto* Actual=Evidence->Values.Find(Criterion->GetStringField(TEXT("field")));
    const auto* Expected=Criterion->Values.Find(TEXT("value"));
    if (!Actual || !Expected || !*Actual || !*Expected) return false;
    if (Criterion->GetStringField(TEXT("comparison"))==TEXT("equals")) return SameValue(*Actual,*Expected);
    return (*Actual)->Type==EJson::Array && (*Actual)->AsArray().ContainsByPredicate(
        [&](const auto& Value){return SameValue(Value,*Expected);});
}
int32 ComparePreferences(const TArray<bool>& Left,const TArray<bool>& Right)
{
    for (int32 I=0;I<Left.Num();++I) if (Left[I]!=Right[I]) return Left[I]?1:-1;
    return 0;
}
#include "OGInventionReview.inl"

// Independently re-evaluate the exact native inquiry facts, selected operands
// and source-owned goal. A source may reason about a partial frontier; it may
// not relabel an unqualified choice, omit a better examined alternative or
// turn an inquiry result into a paid outcome.
bool ValidateFormalDecision(const FOGIntelligencePreparedJob& P,const FObject& Proposal,
    const FObject& Context,const TArray<FPlanNode>& Nodes,FString& Error)
{
    const FObject* Submitted=nullptr;
    if (!Proposal->TryGetObjectField(TEXT("formal_evidence"),Submitted))
    {
        if (Proposal->HasField(TEXT("formal_evidence"))) { Error=TEXT("Formal evidence must be a typed object."); return false; }
        return true;
    }
    FObject Policy;
    if (P.Definition->FormalDecisionJson.IsEmpty() || !Parse(P.Definition->FormalDecisionJson,Policy,Error) || Nodes.Num()!=1 ||
        Proposal->HasField(TEXT("authorship")) || Proposal->HasField(TEXT("continuity")))
    { Error=TEXT("A formal decision requires one actual qualified operation and cannot claim semantic authorship."); return false; }
    const auto& Proof=*Submitted; FString Schema,Kind,Selected;
    bool Prediction=true,Literary=true,Complete=false;
    const TArray<TSharedPtr<FJsonValue>> *Examined=nullptr,*Signature=nullptr;
    if (!Keys(Proof,{TEXT("schema"),TEXT("inquiry_kind"),TEXT("selected_candidate_id"),TEXT("examined_candidate_ids"),
            TEXT("preference_signature"),TEXT("complete_frontier_examined"),TEXT("native_outcome_prediction"),TEXT("literary_competence_claimed")},Error) ||
        !Proof->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.formal-decision-evidence.v1") ||
        !Proof->TryGetStringField(TEXT("inquiry_kind"),Kind) || Kind!=Policy->GetStringField(TEXT("inquiry_kind")) ||
        !Proof->TryGetStringField(TEXT("selected_candidate_id"),Selected) || Selected!=Nodes[0].Id ||
        !Proof->TryGetBoolField(TEXT("native_outcome_prediction"),Prediction) || Prediction ||
        !Proof->TryGetBoolField(TEXT("literary_competence_claimed"),Literary) || Literary ||
        !Proof->TryGetBoolField(TEXT("complete_frontier_examined"),Complete) ||
        (Policy->GetBoolField(TEXT("require_complete_frontier")) && !Complete) ||
        !Proof->TryGetArrayField(TEXT("examined_candidate_ids"),Examined) ||
        !Proof->TryGetArrayField(TEXT("preference_signature"),Signature))
    { Error=TEXT("The formal decision lost its actual inquiry, source goal, selection or uncertainty boundaries."); return false; }
    TSet<FString> Declared;
    for (const auto& Value:*Examined)
    {
        FString Name;
        if (!Value || !Value->TryGetString(Name) || Declared.Contains(Name))
        { Error=TEXT("The formal decision repeats or invents an examined alternative."); return false; }
        Declared.Add(Name);
    }
    const auto& Chosen=Proposal->GetArrayField(TEXT("nodes"))[0]->AsObject();
    const auto& Preferences=Policy->GetArrayField(TEXT("preferences"));
    TMap<FString,TArray<bool>> Qualified; TSet<FString> Observed;
    const TArray<TSharedPtr<FJsonValue>>* History=nullptr;
    if (!Context->TryGetArrayField(TEXT("inquiry_evidence"),History))
    { Error=TEXT("The formal decision has no retained native qualification history."); return false; }
    for (const auto& Value:*History)
    {
        if (!Value || Value->Type!=EJson::Object) continue;
        const auto Feedback=Value->AsObject(); FString Grounding,FeedbackSchema;
        if (!Feedback->TryGetStringField(TEXT("grounding_stamp"),Grounding) || Grounding!=P.GroundingStamp ||
            Id(Feedback,TEXT("job_id"))!=P.JobId || !Feedback->TryGetStringField(TEXT("schema"),FeedbackSchema) ||
            FeedbackSchema!=TEXT("noworld.intelligence-")+Kind+TEXT("-feedback.v1")) continue;
        const FObject *Evidence=nullptr,*Request=nullptr; const TArray<TSharedPtr<FJsonValue>> *Rows=nullptr,*Inputs=nullptr;
        if (!Feedback->TryGetObjectField(Kind==TEXT("dispatch")?TEXT("command_admission_evidence"):TEXT("construction_evidence"),Evidence) ||
            !(*Evidence)->TryGetArrayField(Kind==TEXT("dispatch")?TEXT("alternatives"):TEXT("candidates"),Rows) ||
            !Feedback->TryGetObjectField(TEXT("request"),Request) || !(*Request)->TryGetArrayField(TEXT("candidates"),Inputs)) return false;
        for (const auto& Row:*Rows)
        {
            const auto Actual=Row->AsObject(); const FString Name=Actual->GetStringField(Kind==TEXT("dispatch")?TEXT("candidate_id"):TEXT("id"));
            const auto* Original=Inputs->FindByPredicate([&](const auto& Input){return Input->AsObject()->GetStringField(TEXT("id"))==Name;});
            if (!Original) { Error=TEXT("Native qualification lost its original candidate."); return false; }
            const auto Input=(*Original)->AsObject(); FObject Node;
            if (Kind==TEXT("dispatch"))
            {
                const FObject* PlanNode=nullptr;
                if (!Input->TryGetObjectField(TEXT("plan_node"),PlanNode)) continue;
                Node=MakeShared<FJsonObject>(); Node->Values=(*PlanNode)->Values;
            }
            else { Node=MakeShared<FJsonObject>(); Node->Values=Input->Values; }
            const FString Operation=Node->GetStringField(TEXT("operator"));
            if (!Policy->GetArrayField(TEXT("operator_ids")).ContainsByPredicate([&](const auto& V){return V->AsString()==Operation;})) continue;
            if (Node->GetStringField(TEXT("id"))!=Name || Observed.Contains(Name))
            { Error=TEXT("Formal qualification has inconsistent or repeated candidate identity."); return false; }
            Node->SetArrayField(TEXT("after"),{});
            auto Independent=MakeShared<FJsonObject>(); Independent->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-proposal.v1"));
            Independent->SetArrayField(TEXT("nodes"),{MakeShared<FJsonValueObject>(Node)});
            TArray<FPlanNode> Parsed;
            if (!Plan(Independent,*P.Definition,Context,Parsed,Error) || Parsed.Num()!=1) return false;
            if (Kind==TEXT("dispatch"))
            {
                const auto* Op=Context->GetArrayField(TEXT("operators")).FindByPredicate(
                    [&](const auto& V){return V->AsObject()->GetStringField(TEXT("id"))==Operation;});
                const FObject *Wiring=nullptr,*Dispatch=nullptr;
                if (!Op || !(*Op)->AsObject()->TryGetObjectField(TEXT("inquiry_bindings"),Wiring) ||
                    !(*Wiring)->TryGetObjectField(TEXT("dispatch"),Dispatch)) return false;
                const auto& Content=Parsed[0].ContentBindings.FindRef(FName(*(*Dispatch)->GetStringField(TEXT("content_slot"))));
                const auto& Party=Parsed[0].PartyBindings.FindRef(FName(*(*Dispatch)->GetStringField(TEXT("party_slot"))));
                const auto& Participants=Input->GetArrayField(TEXT("participant_ids"));
                if (Content.Num()!=1 || Content[0]!=Id(Input,TEXT("content_admission_id")) ||
                    Parsed[0].Bindings.FindRef(FName(*(*Dispatch)->GetStringField(TEXT("territory_slot"))))!=Id(Input,TEXT("territory_id")) ||
                    Party.Num()!=Participants.Num()) return false;
                for (int32 I=0;I<Party.Num();++I) if (Party[I].ToString()!=Participants[I]->AsString()) return false;
            }
            Observed.Add(Name);
            if (Name==Selected && Canonical(Node)!=Canonical(Chosen))
            { Error=TEXT("The selected formal operands differ from the actual qualified candidate."); return false; }
            bool Available=false,CompleteAdmission=false;
            Actual->TryGetBoolField(Kind==TEXT("dispatch")?TEXT("can_start_now"):TEXT("qualified_now"),Available);
            if (Kind==TEXT("dispatch"))
            { Actual->TryGetBoolField(TEXT("complete_launch_admission"),CompleteAdmission); Available=Available && CompleteAdmission; }
            for (const auto& Criterion:Policy->GetArrayField(TEXT("requirements")))
                Available=Available && FormalCriterion(Actual,Criterion->AsObject());
            const TArray<TSharedPtr<FJsonValue>>* Declined=nullptr;
            if (Context->TryGetArrayField(TEXT("declined_formal_candidates"),Declined) &&
                Declined->ContainsByPredicate([&](const auto& Entry){return Entry->AsString()==Name;})) Available=false;
            if (!Available) continue;
            TArray<bool> Values; for (const auto& Criterion:Preferences) Values.Add(FormalCriterion(Actual,Criterion->AsObject()));
            Qualified.Add(Name,MoveTemp(Values));
        }
    }
    if (Observed.Num()!=Declared.Num()) { Error=TEXT("The formal decision omitted examined qualification evidence."); return false; }
    for (const auto& Name:Observed) if (!Declared.Contains(Name)) return false;
    const auto* SelectedValues=Qualified.Find(Selected);
    if (!SelectedValues || Signature->Num()!=SelectedValues->Num())
    { Error=TEXT("The selected operation does not satisfy its actual formal goal."); return false; }
    for (int32 I=0;I<Signature->Num();++I)
    { bool Bit=false; if (!(*Signature)[I]->TryGetBool(Bit) || Bit!=(*SelectedValues)[I]) return false; }
    for (const auto& Pair:Qualified) if (Pair.Key!=Selected)
    {
        const int32 Order=ComparePreferences(Pair.Value,*SelectedValues);
        if (Order>0 || (Order==0 && !Policy->GetBoolField(TEXT("allow_equal_alternatives"))))
        { Error=TEXT("The selected operation is dominated or ambiguous under the installed formal preference order."); return false; }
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
        Node->SetObjectField(TEXT("party_bindings"),MakeShared<FJsonObject>());
        Node->SetObjectField(TEXT("content_bindings"),MakeShared<FJsonObject>());
        Node->SetObjectField(TEXT("technique_bindings"),MakeShared<FJsonObject>());
        Node->SetObjectField(TEXT("concept_bindings"),MakeShared<FJsonObject>());
        TArray<TSharedPtr<FJsonValue>> After;
        if (I>0) After.Add(MakeShared<FJsonValueString>(TEXT("fallback_")+LexToString(I-1)));
        Node->SetArrayField(TEXT("after"),After); Nodes.Add(MakeShared<FJsonValueObject>(Node));
    }
    Result->SetArrayField(TEXT("nodes"),Nodes); return Result;
}
bool ResolveValue(const TSharedPtr<FJsonValue>& Value,const TMap<FName,FOGEntityId>& Bindings,const TMap<FName,FOGContentId>& Content,
    const TMap<FName,TArray<FOGContentId>>& ContentSequences,const TMap<FName,TArray<FOGContentId>>& Techniques,
    const TMap<FName,TArray<FOGContentId>>& Concepts,const TMap<FName,TArray<FOGEntityId>>& Parties,
    TSharedPtr<FJsonValue>& Out,FString& Error)
{
    if (!Value) return false;
    if (Value->Type==EJson::String)
    {
        const FString Text=Value->AsString();
        if (Text.StartsWith(TEXT("$party.")))
        {
            const auto* Bound=Parties.Find(FName(*Text.RightChop(7)));
            if (!Bound) { Error=TEXT("An installed operation has an unresolved exact party binding."); return false; }
            TArray<TSharedPtr<FJsonValue>> Values;
            for (const auto& Id:*Bound) Values.Add(MakeShared<FJsonValueString>(Id.ToString()));
            Out=MakeShared<FJsonValueArray>(Values); return true;
        }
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
        if (Text.StartsWith(TEXT("$contents.")) || Text.StartsWith(TEXT("$techniques.")) || Text.StartsWith(TEXT("$concepts.")))
        {
            const bool Learned=Text.StartsWith(TEXT("$techniques.")),OwnedConcept=Text.StartsWith(TEXT("$concepts."));
            const auto* Bound=(OwnedConcept?Concepts:Learned?Techniques:ContentSequences).Find(FName(*Text.RightChop(OwnedConcept?10:Learned?12:10)));
            if (!Bound) { Error=TEXT("An installed operation has an unresolved ordered source operand."); return false; }
            TArray<TSharedPtr<FJsonValue>> Values;
            for (const auto& Id:*Bound) Values.Add(MakeShared<FJsonValueString>(Id.ToString()));
            Out=MakeShared<FJsonValueArray>(Values); return true;
        }
        if (Text.StartsWith(TEXT("$technique.")) || Text.StartsWith(TEXT("$concept.")))
        {
            const bool Concept=Text.StartsWith(TEXT("$concept."));
            const auto* Bound=(Concept?Concepts:Techniques).Find(FName(*Text.RightChop(Concept?9:11)));
            if (!Bound || Bound->Num()!=1) { Error=TEXT("A scalar owned operand requires exactly one admitted actual source instance."); return false; }
            Out=MakeShared<FJsonValueString>((*Bound)[0].ToString()); return true;
        }
    }
    if (Value->Type==EJson::Object)
    {
        auto O=MakeShared<FJsonObject>();
        for (const auto& Pair:Value->AsObject()->Values)
        { TSharedPtr<FJsonValue> V; if (!ResolveValue(Pair.Value,Bindings,Content,ContentSequences,Techniques,Concepts,Parties,V,Error)) return false; O->SetField(Pair.Key,V); }
        Out=MakeShared<FJsonValueObject>(O); return true;
    }
    if (Value->Type==EJson::Array)
    {
        TArray<TSharedPtr<FJsonValue>> Rows;
        for (const auto& Row:Value->AsArray())
        { TSharedPtr<FJsonValue> V; if (!ResolveValue(Row,Bindings,Content,ContentSequences,Techniques,Concepts,Parties,V,Error)) return false; Rows.Add(V); }
        Out=MakeShared<FJsonValueArray>(Rows); return true;
    }
    Out=Value; return true;
}
bool ResolveOperands(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const UOGIntelligenceDefinition& D,
    const FOGEntityId& Perspective,const FPlanNode& Node,const FObject& Current,FOGStrategicRuleContext& Step,
    TMap<FName,FOGContentId>& Content,TMap<FName,TArray<FOGContentId>>& ContentSequences,
    FObject& ContentEvidence,FObject& TechniqueEvidence,FString& Error)
{
    Content.Reset(); ContentSequences.Reset();
    if (!OGKnownInvention::Recheck(Store,D,Perspective,Node.Invention,Step.WorldTick,Error)) return false;
    ContentEvidence=MakeShared<FJsonObject>(); TechniqueEvidence=MakeShared<FJsonObject>();
    auto PartyEvidence=MakeShared<FJsonObject>();
    for (const auto& Slot:Node.Operator->PartySlots)
    {
        TArray<TSharedPtr<FJsonValue>> Members;
        for (const auto& Selected:Node.PartyBindings.FindChecked(Slot.Name))
        {
            if (Slot.bAllowOwnMemory)
            {
                const auto& Prior=Current->GetObjectField(TEXT("own_semantic_memories"))->GetArrayField(TEXT("entries"));
                const auto* Before=Prior.FindByPredicate([&](const auto& V){return V->AsObject()->GetStringField(TEXT("memory_id"))==Selected.ToString();});
                FObject Now;
                if (!FOGIntelligenceMemoryContext::ReadEntry(Store,Perspective,Selected,Step.WorldTick,Now,Error)) return false;
                if (!Before || !Now || Canonical((*Before)->AsObject())!=Canonical(Now))
                { Error=TEXT("A selected memory changed, was forgotten or became inaccessible before the actual plan step."); return false; }
                Members.Add(MakeShared<FJsonValueObject>(Now)); continue;
            }
            bool Found=false; FName Kind; FString State; int64 EntityRevision=0;
            if (!Store.TryReadEntity(Selected,Found,Kind,State,EntityRevision,Error)) return false;
            if (!Found || Kind!=Slot.EntityKind || EntityRevision<0 || Step.WorldTick<0)
            { Error=TEXT("An exact selected party member changed or became unavailable before this plan step."); return false; }
            auto Member=MakeShared<FJsonObject>(); Member->SetStringField(TEXT("entity_id"),Selected.ToString());
            Member->SetStringField(TEXT("entity_kind"),Kind.ToString());
            Member->SetStringField(TEXT("entity_revision"),LexToString(EntityRevision));
            Member->SetStringField(TEXT("observed_tick"),LexToString(Step.WorldTick));
            if (Slot.bAllowOwnedManifestation)
            {
                FOGCharacterManifestationRecord Copy;
                if (!Store.TryReadCharacterManifestation(Selected,Found,Copy,Error)) return false;
                if (!Found || Copy.OwningRulerId!=Perspective || Copy.AcquisitionWorldTick>Step.WorldTick)
                { Error=TEXT("The chosen party no longer belongs to the actual issuing Ruler."); return false; }
                // This is the exact current selected copy. The mission service
                // independently checks recovery, commitment and every source
                // prerequisite; a lost selection never recruits a substitute.
                Member->SetStringField(TEXT("owner_id"),Copy.OwningRulerId.ToString());
                Member->SetStringField(TEXT("active_version_id"),Copy.ActiveVersionId.ToString());
                Member->SetStringField(TEXT("lifecycle"),Copy.LifecycleState.ToString());
            }
            Members.Add(MakeShared<FJsonValueObject>(Member));
        }
        PartyEvidence->SetArrayField(Slot.Name.ToString(),Members);
    }
    Step.Facts->SetObjectField(TEXT("party_bindings"),PartyEvidence);
    FOGIntelligenceContentAdmissionService Admission(Store,Host);
    for (const auto& Slot:Node.Operator->ContentSlots)
    {
        TArray<FOGContentId> Ids; TArray<TSharedPtr<FJsonValue>> Evidence;
        for (const auto& Selected:Node.ContentBindings.FindChecked(Slot.Name))
        {
            const auto* Entry=Current->GetArrayField(TEXT("installed_content")).FindByPredicate(
                [&](const auto& Value){return Value->AsObject()->GetStringField(TEXT("admission_id"))==Selected.ToString();});
            if (!Entry) { Error=TEXT("The selected content admission is absent from the retained canonical context."); return false; }
            const auto Source=(*Entry)->AsObject(); FOGContentId Id;
            if (!Admission.ResolveOperand(Selected,Source->GetStringField(TEXT("semantic_revision")),Slot.bProspectiveIntroduction,Step,Id,Error)) return false;
            Ids.Add(Id); Evidence.Add(MakeShared<FJsonValueObject>(Source));
        }
        if (Ids.Num()==1) Content.Add(Slot.Name,Ids[0]);
        if (Slot.MinimumSelections==1 && Slot.MaximumSelections==1) ContentEvidence->SetObjectField(Slot.Name.ToString(),Evidence[0]->AsObject());
        else ContentEvidence->SetArrayField(Slot.Name.ToString(),Evidence);
        ContentSequences.Add(Slot.Name,MoveTemp(Ids));
    }
    Step.Facts->SetObjectField(TEXT("content_bindings"),ContentEvidence);
    if (!Node.Operator->TechniqueSlots.IsEmpty())
    {
        FObject Actual;
        if (!FOGIntelligenceLearnedTechniqueContext::Project(Store,Host,Perspective,Step.WorldTick,D.MaximumOwnTechniquesExamined,
            D.MaximumOwnTechniqueEvidenceBytes,Actual,Error)) return false;
        const auto& Previous=Current->GetObjectField(TEXT("own_learned_techniques"))->GetArrayField(TEXT("entries"));
        const auto& Now=Actual->GetArrayField(TEXT("entries"));
        for (const auto& Slot:Node.Operator->TechniqueSlots)
        {
            TArray<TSharedPtr<FJsonValue>> Evidence;
            for (const auto& Skill:Node.TechniqueBindings.FindChecked(Slot.Name))
            {
                const auto Matches=[&](const auto& Value){return Value->AsObject()->GetStringField(TEXT("skill_id"))==Skill.ToString();};
                const auto* Before=Previous.FindByPredicate(Matches); const auto* After=Now.FindByPredicate(Matches);
                if (!Before || !After || Canonical((*Before)->AsObject())!=Canonical((*After)->AsObject()))
                { Error=TEXT("A selected learned input changed or became unavailable before this actual plan step."); return false; }
                Evidence.Add(*After);
            }
            TechniqueEvidence->SetArrayField(Slot.Name.ToString(),Evidence);
        }
    }
    Step.Facts->SetObjectField(TEXT("technique_bindings"),TechniqueEvidence);
    auto ConceptEvidence=MakeShared<FJsonObject>();
    if (!Node.Operator->ConceptSlots.IsEmpty() || Node.Operator->Slots.ContainsByPredicate([](const auto& Slot){return Slot.bAllowControlledCore;}))
    {
        FObject Actual;
        if (!FOGIntelligenceDomainConceptContext::Project(Store,Host,Perspective,Step.WorldTick,D.MaximumDomainCoresExamined,
            D.MaximumDomainConcepts,D.MaximumDomainContextBytes,Actual,Error)) return false;
        const auto& Previous=Current->GetObjectField(TEXT("owned_domain_concepts"))->GetArrayField(TEXT("cores"));
        const auto& Now=Actual->GetArrayField(TEXT("cores")); TMap<FName,FObject> SelectedCores;
        for (const auto& Slot:Node.Operator->Slots)
        {
            if (!Slot.bAllowControlledCore) continue;
            const auto Core=Node.Bindings.FindRef(Slot.Name);
            const auto Matches=[&](const auto& Value){return Id(Value->AsObject(),TEXT("core_id"))==Core;};
            const auto* Before=Previous.FindByPredicate(Matches); const auto* After=Now.FindByPredicate(Matches);
            if (!Before || !After || Canonical((*Before)->AsObject())!=Canonical((*After)->AsObject()))
            { Error=TEXT("The selected Core, actual Concept state or sovereign authority changed before this plan step."); return false; }
            if (Node.Invention.IsConcept() && (*After)->AsObject()->GetStringField(TEXT("profile_id"))!=Node.Invention.Profile)
            { Error=TEXT("The selected invention no longer belongs to the exact active Core profile."); return false; }
            SelectedCores.Add(Slot.Name,(*After)->AsObject());
        }
        for (const auto& Slot:Node.Operator->ConceptSlots)
        {
            const auto* Core=SelectedCores.Find(Slot.CoreSlot);
            if (!Core) { Error=TEXT("The selected Concept role has no current exact Core binding."); return false; }
            auto Evidence=MakeShared<FJsonObject>(); Evidence->SetStringField(TEXT("core_id"),(*Core)->GetStringField(TEXT("core_id")));
            Evidence->SetStringField(TEXT("source_witness"),(*Core)->GetStringField(TEXT("source_witness")));
            Evidence->SetObjectField(TEXT("definition_provenance"),(*Core)->GetObjectField(TEXT("definition_provenance")));
            TArray<TSharedPtr<FJsonValue>> Inputs;
            for (const auto& Concept:Node.ConceptBindings.FindChecked(Slot.Name))
            {
                const auto* Found=(*Core)->GetArrayField(TEXT("concepts")).FindByPredicate(
                    [&](const auto& Value){return Value->AsObject()->GetStringField(TEXT("concept_id"))==Concept.ToString();});
                if (!Found) { Error=TEXT("A selected actual Concept became unavailable before the plan step."); return false; }
                Inputs.Add(*Found);
            }
            Evidence->SetArrayField(TEXT("inputs"),Inputs); ConceptEvidence->SetObjectField(Slot.Name.ToString(),Evidence);
        }
    }
    Step.Facts->SetObjectField(TEXT("concept_bindings"),ConceptEvidence); return true;
}
// Verify current command authority in the same transaction as settlement.
bool CommandAuthority(IOGWorldStore& Store,const FOGEntityId& Actor,const FOGEntityId& ArmyId,
    const FOGEntityId& Territory,int64 Tick,FString& Error)
{
    bool Found=false; FOGArmyRecord Army; FOGFactionRecord Faction;
    if (!ArmyId.IsValid() || !Store.TryReadArmy(ArmyId,Found,Army,Error) || !Found ||
        !Store.TryReadFaction(Army.FactionId,Found,Faction,Error) || !Found)
    { if (Error.IsEmpty()) Error=TEXT("The selected army has no actual current command authority."); return false; }
    if (Faction.LeaderRulerId.IsValid() && Faction.LeaderRulerId==Actor) return true;
    bool Allowed=false;
    FOGEntityId Scope=Territory;
    if (!Scope.IsValid() && Army.LocationId.IsValid())
    {
        FOGLocationRecord Location;
        if (!Store.TryReadLocation(Army.LocationId,Found,Location,Error)) return false;
        if (Found && Location.CreatedWorldTick<=Tick) Scope=Location.TerritoryId;
    }
    if (Faction.LeaderRulerId.IsValid() && Scope.IsValid() &&
        !FOGSovereigntyService(Store).HasDelegatedPermission(Faction.LeaderRulerId,Actor,Scope,TEXT("military"),Tick,Allowed,Error))
        return false;
    if (!Allowed) Error=TEXT("The issuing individual lacks the current military command or delegated territory permission.");
    return Allowed;
}
bool ResolveEffects(IOGWorldStore& Store,const FPlanNode& Node,const FOGStrategicRuleContext& C,
    const TMap<FName,FOGContentId>& Content,const TMap<FName,TArray<FOGContentId>>& ContentSequences,
    TArray<FOGWorldStrategicEventEffect>& Effects,const FObject& Receipt,FString& Error)
{
    Effects.Reset();
    for (const auto& Source:Node.Operator->Effects)
    {
        FObject Original; TSharedPtr<FJsonValue> Resolved;
        if (!Parse(Source.PayloadJson,Original,Error) || !ResolveValue(MakeShared<FJsonValueObject>(Original),C.Bindings,Content,
            ContentSequences,Node.TechniqueBindings,Node.ConceptBindings,Node.PartyBindings,Resolved,Error)) return false;
        const auto Payload=Resolved->AsObject();
        if (Source.Kind==TEXT("military_operation"))
        {
            const TArray<TSharedPtr<FJsonValue>>* Armies=nullptr;
            if (!Payload->TryGetArrayField(TEXT("army_ids"),Armies) || Armies->IsEmpty())
            { Error=TEXT("An autonomous military order requires actual commanded forces."); return false; }
            for (const auto& Value:*Armies)
            {
                FString Text; FGuid Guid;
                if (!Value || !Value->TryGetString(Text) || !FGuid::Parse(Text,Guid) ||
                    !CommandAuthority(Store,C.ActorId,FOGEntityId(Guid),Id(Payload,TEXT("territory_id")),C.WorldTick,Error))
                { if (Error.IsEmpty()) Error=TEXT("An autonomous military order selected an invalid force."); return false; }
            }
        }
        if (Source.Kind==TEXT("shipment"))
        {
            for (const TCHAR* Key:{TEXT("moving_army_id"),TEXT("reinforce_army_id")})
            {
                if (!Payload->HasField(Key)) continue;
                const auto Army=Id(Payload,Key);
                if (!Army.IsValid() || !CommandAuthority(Store,C.ActorId,Army,FOGEntityId(),C.WorldTick,Error))
                { if (Error.IsEmpty()) Error=TEXT("An autonomous army shipment has no actual military authority."); return false; }
            }
        }
        FOGWorldStrategicEventEffect E=Source; E.PayloadJson=Json(Payload); Effects.Add(E);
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
    if (!Context(D,P.PerspectiveId,Cause,Tick,Current,Error) || !ThreadMemory(Store,State,D.MaximumMemoryJobs,Tick,
        D.Perspective==EOGIntelligencePerspective::WorldAuthor,Cause,Memory,Error)) return false;
    Current->SetObjectField(TEXT("thread_memory"),Memory);
    if (!OGPersonalAgency::Project(Store,D,P.PerspectiveId,Tick,Host,Current,Error)) return false;
    auto MemoryContext=RuleContext(P.PerspectiveId,Cause,Tick,Current); MemoryContext.PackageHost=Host;
    FOGIntelligenceContinuityService Continuity(Store); FObject Notes;
    if (!Continuity.Project(D,P.DefinitionFingerprint,P.ThreadId,MemoryContext,Notes,Error)) return false;
    Current->SetObjectField(TEXT("continuity_memory"),Notes);
    if (!D.AuthorshipRules.IsEmpty())
    {
        FObject Narrative;
        if (!FOGNarrativeAuthorshipService(Store,Host).Project(D,P.PerspectiveId,P.ThreadId,MemoryContext,Narrative,Error)) return false;
        Current->SetObjectField(TEXT("authorship_memory"),Narrative);
    }
    FString Grounding;
    if (!Hash(Canonical(Current),Grounding,Error)) return false;
    if (Grounding!=P.GroundingStamp)
    { Error=TEXT("The qualification evidence no longer describes the current perspective."); return false; }
    EvaluationFeedback(State,Current,Grounding); FString Stamp;
    if (!Hash(Canonical(Current),Stamp,Error)) return false;
    if (Stamp!=P.ContextStamp) { Error=TEXT("Relevant canonical knowledge or circumstances changed; the proposal must be reconsidered."); return false; }
    return true;
}

bool FOGIntelligenceService::Settle(const FOGIntelligencePreparedJob& P,const FOGAsterionInvocationResult& Result,
    int64 Tick,const FOGWorldStrategicEffectExecutor& Execute,FString& Error,FString* DeclinedFormalCandidate)
{
    if (DeclinedFormalCandidate) DeclinedFormalCandidate->Reset();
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
    FString OutputSchema;
    if (Proposal->TryGetStringField(TEXT("schema"),OutputSchema) && OutputSchema==TEXT("noworld.intelligence-unavailable.v1"))
    {
        FString Reason;
        if (!Keys(Proposal,{TEXT("schema"),TEXT("job_id"),TEXT("context_stamp"),TEXT("reason"),TEXT("missing_roles"),TEXT("retained_analysis")},Error) ||
            !Proposal->TryGetStringField(TEXT("reason"),Reason) || Reason.IsEmpty() ||
            !Proposal->HasTypedField<EJson::Array>(TEXT("missing_roles"))) return false;
        Error=FString::Printf(TEXT("The retained operational intelligence is waiting for its actual competence or evidence: %s"),*Reason);
        return false;
    }
    TArray<FPlanNode> Nodes;
    if (!Plan(Proposal,D,Current,Nodes,Error) || !ValidateFormalDecision(P,Proposal,Current,Nodes,Error)) return false;
    if (Proposal->HasField(TEXT("personal_intent")) && (Deterministic || !Nodes.IsEmpty() ||
        Proposal->HasField(TEXT("turn_preference")) || Proposal->HasField(TEXT("formal_evidence")) ||
        Proposal->HasField(TEXT("authorship"))))
    { Error=TEXT("A personal intention cannot authorize gameplay or public narrative changes."); return false; }
    if (Proposal->HasField(TEXT("turn_preference")) && (Deterministic || !Nodes.IsEmpty() || Proposal->HasField(TEXT("continuity")) ||
        Proposal->HasField(TEXT("authorship")) || Proposal->HasField(TEXT("formal_evidence"))))
    { Error=TEXT("An advisory Turn selection cannot also execute a plan or create an authorial fact."); return false; }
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
    FOGEntityId ConstructionInquiry;
    if (!ReviewedInvention(Store,P,Tick,Proposal,Current,Nodes,Deterministic,ConstructionInquiry,Error)) return false;
    TArray<TSharedPtr<FJsonValue>> Applied;
    TMap<FString,FOGEntityId> AppliedNodes;
    for (const auto& Node:Nodes)
    {
        FOGStrategicRuleContext Step=C;
        for (const auto& Binding:Node.Bindings) Step.Bindings.Add(Binding.Key,Binding.Value);
        if (const auto* Target=Step.Bindings.Find(TEXT("target"))) Step.TargetId=*Target;
        if (const auto* Subject=Step.Bindings.Find(TEXT("subject"))) Step.SubjectId=*Subject;
        if (const auto* Location=Step.Bindings.Find(TEXT("location"))) Step.LocationId=*Location;
        if (const auto* Territory=Step.Bindings.Find(TEXT("territory"))) Step.TerritoryId=*Territory;
        Step.Evidence=MakeShared<FJsonObject>(); Step.Facts=MakeShared<FJsonObject>(); Step.Facts->Values=C.Facts->Values;
        TMap<FName,FOGContentId> Content; TMap<FName,TArray<FOGContentId>> ContentSequences;
        FObject ContentEvidence,TechniqueEvidence;
        if (!ResolveOperands(Store,Host,D,P.PerspectiveId,Node,Current,Step,Content,ContentSequences,ContentEvidence,TechniqueEvidence,Error)) return false;
        bool Allowed=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Node.Operator->RequirementsJson,Step,Allowed,Error)) return false;
        // Only a validated formal choice explicitly declined by the canonical
        // executor or its rules may be excluded. Technical errors never do so.
        const auto Declined=[&](const FString& Reason)
        {
            if (DeclinedFormalCandidate && Proposal->HasField(TEXT("formal_evidence"))) *DeclinedFormalCandidate=Node.Id;
            Error=Reason; return false;
        };
        if (!Allowed) return Declined(TEXT("An intelligence plan step no longer satisfies its actual gameplay prerequisites."));
        const auto NodeReceipt=Stable(P.JobId.ToString()+TEXT(":plan:")+P.ContextStamp+TEXT(":node:")+Node.Id);
        auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-plan-node.v1"));
        Payload->SetStringField(TEXT("intelligence_definition_id"),D.DefinitionId.ToString());
        Payload->SetStringField(TEXT("job_id"),P.JobId.ToString()); Payload->SetStringField(TEXT("thread_id"),P.ThreadId.ToString());
        Payload->SetStringField(TEXT("source_event_id"),P.SourceEventId.ToString()); Payload->SetStringField(TEXT("node_id"),Node.Id);
        Payload->SetStringField(TEXT("operator_id"),Node.Operator->OperatorId.ToString());
        if (ConstructionInquiry.IsValid())
        {
            FOGWorldIndividualView Actor;
            if (!FOGCharacterWorldStateService::ReadIndividualAt(Store,P.PerspectiveId,Tick,Actor,Error) ||
                !Actor.bAvailable || !Actor.LifeId.IsValid() || Actor.EntityId!=P.PerspectiveId) return false;
            const auto& Review=Proposal->GetObjectField(TEXT("construction_review"));
            Payload->SetStringField(TEXT("construction_life_id"),Actor.LifeId.ToString());
            Payload->SetStringField(TEXT("construction_inquiry_id"),ConstructionInquiry.ToString());
            Payload->SetStringField(TEXT("construction_proposal_digest"),Review->GetStringField(TEXT("proposal_digest")));
            Payload->SetStringField(TEXT("construction_critic_digest"),Review->GetStringField(TEXT("critic_digest")));
        }
        Payload->SetStringField(TEXT("actor_id"),Step.ActorId.ToString()); Payload->SetStringField(TEXT("subject_id"),Step.SubjectId.ToString());
        Payload->SetStringField(TEXT("location_id"),Step.LocationId.ToString()); Payload->SetStringField(TEXT("target_id"),Step.TargetId.ToString());
        Payload->SetObjectField(TEXT("definition_provenance"),State->GetObjectField(TEXT("definition_provenance")));
        Payload->SetObjectField(TEXT("world_state_inputs"),Step.Evidence);
        Payload->SetObjectField(TEXT("content_operands"),ContentEvidence);
        Payload->SetObjectField(TEXT("party_operands"),Step.Facts->GetObjectField(TEXT("party_bindings")));
        Payload->SetObjectField(TEXT("technique_operands"),TechniqueEvidence);
        Payload->SetObjectField(TEXT("concept_operands"),Step.Facts->GetObjectField(TEXT("concept_bindings")));
        Payload->SetStringField(TEXT("context_stamp"),P.ContextStamp); Payload->SetBoolField(TEXT("effects_applied"),true);
        Payload->SetBoolField(TEXT("deterministic_fallback"),Deterministic);
        TArray<FOGWorldStrategicEventEffect> Effects;
        if (!ResolveEffects(Store,Node,Step,Content,ContentSequences,Effects,Payload,Error)) return false;
        Payload->SetStringField(TEXT("effect_count_exact"),LexToString(Effects.Num()));
        TArray<TSharedPtr<FJsonValue>> EffectKinds;
        for (const auto& Effect:Effects) EffectKinds.Add(MakeShared<FJsonValueString>(Effect.Kind.ToString()));
        Payload->SetArrayField(TEXT("effect_kinds"),EffectKinds);
        FOGWorldEvent Event; Event.EventId=NodeReceipt; Event.EventType=TEXT("world.strategic_resolved");
        Event.PrimaryEntity=P.PerspectiveId; Event.RelatedEntities={P.JobId,P.ThreadId,P.SourceEventId}; Event.WorldTick=Tick;
        for (const auto& Binding:Node.Bindings) Event.RelatedEntities.AddUnique(Binding.Value);
        for (const auto& Party:Node.PartyBindings) for (const auto& Member:Party.Value) Event.RelatedEntities.AddUnique(Member);
        Event.bChronicleEligible=false; Event.PayloadJson=Json(Payload);
        if (!Store.AppendWorldEvent(Event,Error)) return false;
        bool Succeeded=false; FString Failure;
        if (!Execute(Effects,Step,NodeReceipt,Succeeded,Failure,Error)) return false;
        if (!Succeeded) return Declined(Failure.IsEmpty()?TEXT("The canonical executor declined a proposed intelligence operation."):Failure);
        // A successful callback is not sufficient proof. Require the exact
        // canonical receipt from each committed effect before accepting the node.
        int32 ReceiptBudget=Effects.Num(); FObject Actual;
        if (!FOGIntelligenceOutcomeFeedback::ProjectNode(Store,NodeReceipt,P.JobId,P.ThreadId,P.PerspectiveId,
            Tick,false,ReceiptBudget,nullptr,Actual,Error) || !Actual->GetBoolField(TEXT("effect_coverage_complete"))) return false;
        bool Valid=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Node.Operator->PostconditionsJson,Step,Valid,Error)) return false;
        if (!Valid) return Declined(TEXT("The proposed operation did not satisfy its installed postconditions."));
        Applied.Add(MakeShared<FJsonValueString>(NodeReceipt.ToString()));
        AppliedNodes.Add(Node.Id,NodeReceipt);
    }
    if (!Continuity.Apply(P,Proposal,C,AppliedNodes,Error)) return false;
    if (!FOGNarrativeAuthorshipService(Store,Host).Apply(P,Proposal,C,AppliedNodes,Error)) return false;
    bool Goal=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,D.GoalSatisfiedJson,C,Goal,Error)) return false;
    State->SetStringField(TEXT("status"),Nodes.IsEmpty() && !Proposal->HasField(TEXT("authorship"))?TEXT("no_action"):TEXT("applied"));
    State->SetObjectField(TEXT("accepted_proposal"),Proposal); State->SetArrayField(TEXT("applied_node_receipts"),Applied);
    State->SetBoolField(TEXT("deterministic_fallback"),Deterministic); State->SetBoolField(TEXT("goal_satisfied"),Goal);
    State->SetStringField(TEXT("settled_tick"),LexToString(Tick));
    if (!Deterministic)
    { State->SetStringField(TEXT("native_invocation_json"),Result.ReplyJson); State->SetStringField(TEXT("native_capabilities_json"),Result.CapabilitiesJson);
        if (!Result.OperationalKnowledgeJson.IsEmpty()) State->SetStringField(TEXT("operational_knowledge_json"),Result.OperationalKnowledgeJson); }
    else State->SetStringField(TEXT("fallback_reason"),Result.Error);
    const auto Settlement=Stable(P.JobId.ToString()+TEXT(":settled")); State->SetStringField(TEXT("settlement_receipt_id"),Settlement.ToString());
    if (!OGGroundedTurnPreference::Bind(Store,P,Current,Proposal,State,Tick,Error) ||
        !OGPersonalAgency::Bind(Store,P,Current,Proposal,State,Tick,Error)) return false;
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
    if (!Keys(Request,{TEXT("schema"),TEXT("job_id"),TEXT("context_stamp"),TEXT("battle_id"),TEXT("model_fact_key"),TEXT("scenarios"),TEXT("turn_basis")},Error) ||
        Id(Request,TEXT("job_id"))!=P.JobId || !Request->TryGetStringField(TEXT("context_stamp"),Stamp) || Stamp!=P.ContextStamp ||
        !Request->TryGetStringField(TEXT("model_fact_key"),FactText) || !D.CombatModelFactKeys.Contains(FName(*FactText)))
    { if (Error.IsEmpty()) Error=TEXT("The combat inquiry is not bound to its exact admitted perspective, model key and context."); return false; }
    const auto BattleId=Id(Request,TEXT("battle_id"));
    if (!BattleId.IsValid()) { Error=TEXT("A combat inquiry must name the actual encounter."); return false; }
    if (!OGGroundedTurnPreference::VerifyQuestion(P,Current,Request,Error)) return false;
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
    const auto ReadIntent=[&](const TSharedPtr<FJsonValue>& Action,FOGCombatCandidateIntent& Intent)
    {
        if (!Action || Action->Type!=EJson::Object) { Error=TEXT("A combat intent must be an object."); return false; }
        const auto IntentObject=Action->AsObject(); FString Skill; const TArray<TSharedPtr<FJsonValue>>* Targets=nullptr;
        if (!Keys(IntentObject,{TEXT("source_unit_id"),TEXT("skill_id"),TEXT("target_unit_ids")},Error) ||
            !IntentObject->TryGetStringField(TEXT("skill_id"),Skill) || !IntentObject->TryGetArrayField(TEXT("target_unit_ids"),Targets))
        { if (Error.IsEmpty()) Error=TEXT("A combat intent may select only an admitted source, skill and targets."); return false; }
        Intent.SourceUnitId=Id(IntentObject,TEXT("source_unit_id")); Intent.SkillId=FOGContentId(Skill);
        if (!Intent.SourceUnitId.IsValid() || !Intent.SkillId.IsValid())
        { Error=TEXT("A combat intent requires valid source and skill identities."); return false; }
        TSet<FOGEntityId> Unique;
        for (const auto& Target:*Targets)
        {
            FString Text; FGuid Guid;
            if (!Target || !Target->TryGetString(Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid() || Unique.Contains(FOGEntityId(Guid)))
            { Error=TEXT("A combat intent contains an invalid or duplicate participant identity."); return false; }
            Unique.Add(FOGEntityId(Guid)); Intent.TargetUnitIds.Add(FOGEntityId(Guid));
        }
        return true;
    };
    for (const auto& Row:*Rows)
    {
        if (!Row || Row->Type!=EJson::Object) { Error=TEXT("A combat scenario must be a typed intent object."); return false; }
        const auto Object=Row->AsObject(); const TArray<TSharedPtr<FJsonValue>>* Actions=nullptr; FString Name;
        if (!Keys(Object,{TEXT("id"),TEXT("sample_id"),TEXT("actions"),TEXT("plan")},Error) ||
            !Object->TryGetStringField(TEXT("id"),Name) || !Token(Name) ||
            Object->HasField(TEXT("actions"))==Object->HasField(TEXT("plan")))
        { if (Error.IsEmpty()) Error=TEXT("A combat scenario requires a stable ID and exactly one explicit action list or adaptive plan."); return false; }
        const bool Adaptive=Object->HasField(TEXT("plan"));
        if (!Object->TryGetArrayField(Adaptive?TEXT("plan"):TEXT("actions"),Actions) || !Actions || Actions->IsEmpty() ||
            Actions->Num()>D.MaximumCombatActions-ActionCount)
        { Error=TEXT("The combat inquiry exceeds its complete action grant or has no decisions."); return false; }
        FOGCombatCandidateScenario Scenario; Scenario.Id=FName(*Name);
        Scenario.SampleId=Id(Object,TEXT("sample_id"));
        for (const auto& Action:*Actions)
        {
            if (!Adaptive)
            {
                FOGCombatCandidateIntent Intent;
                if (++ActionCount>D.MaximumCombatActions || !ReadIntent(Action,Intent)) return false;
                Scenario.Actions.Add(MoveTemp(Intent)); continue;
            }
            const TArray<TSharedPtr<FJsonValue>>* Alternatives=nullptr;
            const auto Step=Action && Action->Type==EJson::Object?Action->AsObject():nullptr;
            if (!Step || !Keys(Step,{TEXT("alternatives")},Error) || !Step->TryGetArrayField(TEXT("alternatives"),Alternatives) ||
                !Alternatives || Alternatives->IsEmpty() || Alternatives->Num()>D.MaximumCombatActions-ActionCount)
            { if (Error.IsEmpty()) Error=TEXT("An adaptive decision requires explicit alternatives within the complete action grant."); return false; }
            ActionCount+=Alternatives->Num();
            auto& PlanStep=Scenario.Plan.AddDefaulted_GetRef();
            for (const auto& Choice:*Alternatives)
            {
                FOGCombatCandidateIntent Intent;
                if (!ReadIntent(Choice,Intent)) return false;
                PlanStep.Alternatives.Add(MoveTemp(Intent));
            }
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
    if (Battle && !OGGroundedTurnPreference::AttachFrontier(Store,P,Cause,*Battle,Evaluation,Feedback,Error)) return false;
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
        if (!Keys(Object,{TEXT("id"),TEXT("content_admission_id"),TEXT("territory_id"),TEXT("participant_ids"),TEXT("plan_node")},Error) ||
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

bool FOGIntelligenceService::EvaluateDevelopmentInquiry(const FOGIntelligencePreparedJob& P,const FOGAsterionInvocationResult& Result,
    int64 Tick,bool& bHandled,bool& bRetry,FString& Error)
{
    bHandled=false; bRetry=false;
    if (!Result.bSucceeded || Result.bCancelled) return true;
    FObject Reply; const FObject* Output=nullptr; FString Schema;
    if (!Parse(Result.ReplyJson,Reply,Error) || !Reply->TryGetObjectField(TEXT("result"),Output)) return false;
    if (!(*Output)->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.intelligence-development-inquiry.v1")) return true;
    bHandled=true; const auto Request=*Output;
    FObject State,Current; FOGWorldEvent Cause;
    if (!RevalidatePrepared(P,Tick,State,Current,Cause,Error)) return false;
    if (Terminal(State)) return true;
    const auto& D=*P.Definition; FString Stamp;
    if (!D.bAllowDevelopmentInquiries || !Keys(Request,{TEXT("schema"),TEXT("job_id"),TEXT("context_stamp"),TEXT("candidates")},Error) ||
        Id(Request,TEXT("job_id"))!=P.JobId || !Request->TryGetStringField(TEXT("context_stamp"),Stamp) || Stamp!=P.ContextStamp)
    { if (Error.IsEmpty()) Error=TEXT("The construction inquiry lacks its installed authority or exact request/context binding."); return false; }
    int64 Count=0; FString CountText; State->TryGetStringField(TEXT("development_inquiry_count"),CountText);
    if (!CountText.IsEmpty() && (!LexTryParseString(Count,*CountText) || Count<0))
    { Error=TEXT("The construction inquiry work history is invalid."); return false; }
    if (Count>=D.MaximumDevelopmentInquiriesPerContext)
    { Error=TEXT("The responsibility exhausted its construction inquiry grant for these unchanged circumstances."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Request->TryGetArrayField(TEXT("candidates"),Rows) || Rows->IsEmpty() || Rows->Num()>D.MaximumDevelopmentCandidates)
    { Error=TEXT("The construction inquiry exceeds its complete candidate grant."); return false; }
    auto Base=RuleContext(P.PerspectiveId,Cause,Tick,Current); Base.PackageHost=Host;
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,D.EligibilityJson,Base,Eligible,Error)) return false;
    if (!Eligible) { Error=TEXT("The current circumstances no longer admit this responsibility's construction inquiry."); return false; }
    auto Evidence=MakeShared<FJsonObject>(); Evidence->SetStringField(TEXT("schema"),TEXT("noworld.development-candidate-evidence.v1"));
    Evidence->SetStringField(TEXT("kind"),TEXT("current_own_native_construction_qualification"));
    Evidence->SetBoolField(TEXT("acquisition_granted"),false); Evidence->SetBoolField(TEXT("commit_admission_complete"),false);
    Evidence->SetBoolField(TEXT("execution_boundary_evaluated"),false); Evidence->SetBoolField(TEXT("root_consumption_evaluated"),false);
    Evidence->SetBoolField(TEXT("post_learning_effects_evaluated"),false); Evidence->SetBoolField(TEXT("future_prediction"),false);
    TArray<TSharedPtr<FJsonValue>> Outcomes; TArray<FOGEntityId> Sources; TSet<FString> CandidateIds; int64 SelectedInputs=0;
    FOGIntelligenceContentAdmissionService Admission(Store,Host);
    for (const auto& Value:*Rows)
    {
        if (!Value || Value->Type!=EJson::Object) { Error=TEXT("A construction candidate must be a typed operator selection."); return false; }
        const auto Candidate=Value->AsObject(); FString Name;
        if (!Keys(Candidate,{TEXT("id"),TEXT("operator"),TEXT("bindings"),TEXT("party_bindings"),TEXT("content_bindings"),TEXT("technique_bindings"),TEXT("concept_bindings")},Error) ||
            !Candidate->TryGetStringField(TEXT("id"),Name) || !Token(Name) || CandidateIds.Contains(Name))
        { if (Error.IsEmpty()) Error=TEXT("Construction alternatives require distinct exact candidate identities."); return false; }
        CandidateIds.Add(Name);
        // Each candidate is an independent alternative against the same actual
        // state. Reusing an operator here does not authorize repeated execution.
        auto NodeObject=MakeShared<FJsonObject>(); NodeObject->Values=Candidate->Values;
        NodeObject->SetArrayField(TEXT("after"),{});
        auto Proposal=MakeShared<FJsonObject>(); Proposal->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-proposal.v1"));
        Proposal->SetArrayField(TEXT("nodes"),{MakeShared<FJsonValueObject>(NodeObject)});
        TArray<FPlanNode> Nodes;
        if (!Plan(Proposal,D,Current,Nodes,Error) || Nodes.Num()!=1) return false;
        const auto& Node=Nodes[0];
        if (Node.Operator->Effects.Num()!=1 || Node.Operator->Effects[0].Kind!=TEXT("character_advancement"))
        { Error=TEXT("Construction inquiry supports a single canonical development effect, without executing other consequences."); return false; }
        auto Step=Base; Step.Evidence=MakeShared<FJsonObject>(); Step.Facts=MakeShared<FJsonObject>(); Step.Facts->Values=Base.Facts->Values;
        for (const auto& Binding:Node.Bindings) Step.Bindings.Add(Binding.Key,Binding.Value);
        if (const auto* Subject=Step.Bindings.Find(TEXT("subject"))) Step.SubjectId=*Subject;
        if (const auto* Target=Step.Bindings.Find(TEXT("target"))) Step.TargetId=*Target;
        if (const auto* Location=Step.Bindings.Find(TEXT("location"))) Step.LocationId=*Location;
        if (const auto* Territory=Step.Bindings.Find(TEXT("territory"))) Step.TerritoryId=*Territory;
        TMap<FName,FOGContentId> Content; TMap<FName,TArray<FOGContentId>> ContentSequences;
        FObject ContentEvidence,TechniqueEvidence;
        if (!ResolveOperands(Store,Host,D,P.PerspectiveId,Node,Current,Step,Content,ContentSequences,ContentEvidence,TechniqueEvidence,Error)) return false;
        auto Receipt=MakeShared<FJsonObject>(); TArray<FOGWorldStrategicEventEffect> Effects;
        if (!ResolveEffects(Store,Node,Step,Content,ContentSequences,Effects,Receipt,Error)) return false;
        FObject Payload;
        if (!Parse(Effects[0].PayloadJson,Payload,Error)) return false;
        const auto Entity=[&](const TCHAR* Field)
        {
            FString Text; if (!Payload->TryGetStringField(Field,Text)) return FOGEntityId();
            return FOGStrategicRuleExecution::ResolveEntity(Text.StartsWith(TEXT("$"))?Text.Mid(1):Text,Step);
        };
        FOGCharacterAdvancementRequest Development; Development.ActorId=P.PerspectiveId; Development.SubjectId=Entity(TEXT("subject_id"));
        Development.SourceEventId=Entity(TEXT("source_event_id"));
        Development.RequestId=Stable(P.JobId.ToString()+TEXT(":construction-inquiry:")+P.ContextStamp+TEXT(":")+Node.Id);
        FString DefinitionId;
        if (Development.SubjectId!=P.PerspectiveId || !Development.SourceEventId.IsValid() ||
            !Payload->TryGetStringField(TEXT("definition_id"),DefinitionId) || !FOGContentId(DefinitionId).IsValid())
        { Error=TEXT("A construction inquiry may qualify only its actual perspective and a real source event/definition."); return false; }
        Development.DefinitionId=FOGContentId(DefinitionId);
        bool SourceKnown=Development.SourceEventId==P.SourceEventId;
        for (const auto& Fact:Current->GetArrayField(TEXT("knowledge")))
            if (Id(Fact->AsObject(),TEXT("source_event"))==Development.SourceEventId) SourceKnown=true;
        for (const auto& Technique:Current->GetObjectField(TEXT("own_learned_techniques"))->GetArrayField(TEXT("entries")))
            if (Id(Technique->AsObject(),TEXT("learning_receipt_id"))==Development.SourceEventId) SourceKnown=true;
        if (!SourceKnown) { Error=TEXT("A construction inquiry cannot inspect an unobserved developmental cause."); return false; }
        const FObject* Selections=nullptr;
        if (Payload->HasField(TEXT("selections")))
        {
            if (!Payload->TryGetObjectField(TEXT("selections"),Selections))
            { Error=TEXT("Construction selections require named canonical input instances."); return false; }
            for (const auto& Pair:(*Selections)->Values)
            {
                FString Text; const FName Role(*Pair.Key);
                if (Role.IsNone() || Development.Selections.Contains(Role) || !Pair.Value || !Pair.Value->TryGetString(Text))
                { Error=TEXT("The actual construction has an invalid canonical selection role."); return false; }
                const auto Selected=FOGStrategicRuleExecution::ResolveEntity(Text.StartsWith(TEXT("$"))?Text.Mid(1):Text,Step);
                if (!Selected.IsValid()) { Error=TEXT("A construction input instance is unavailable."); return false; }
                Development.Selections.Add(Role,Selected);
            }
        }
        if (!Development.ReadSkillInputs(Payload,TEXT("skill_inputs"),TEXT("skill_input_sequences"),Error)) return false;
        int64 Inputs=static_cast<int64>(Development.SkillInputs.Num())+Development.Selections.Num();
        for (const auto& Pair:Development.SkillInputSequences) Inputs+=Pair.Value.Num();
        if (Inputs>D.MaximumDevelopmentSelectedInputs-SelectedInputs)
        { Error=TEXT("The construction inquiry exceeds its complete selected-input work grant."); return false; }
        SelectedInputs+=Inputs;
        const auto* AdmissionEntry=Current->GetArrayField(TEXT("installed_content")).FindByPredicate([&](const auto& Entry)
        {
            const auto Item=Entry->AsObject();
            return Item->GetStringField(TEXT("definition_system"))==TEXT("character_advancement") &&
                Item->GetStringField(TEXT("definition_id"))==DefinitionId && (!Node.Invention.Specialized ||
                    Item->GetStringField(TEXT("admission_id"))==Node.Invention.Admission);
        });
        if (!AdmissionEntry) { Error=TEXT("The proposed developmental rule is outside its actual semantic discovery/admission."); return false; }
        const auto Admitted=(*AdmissionEntry)->AsObject(); FOGContentId RuleId;
        if (!Admission.ResolveOperand(Id(Admitted,TEXT("admission_id")),Admitted->GetStringField(TEXT("semantic_revision")),false,Step,RuleId,Error) ||
            RuleId!=Development.DefinitionId) return false;
        auto* Library=UOGDefinitionLibrary::Get(); const auto* Rule=Library?Cast<UOGCharacterAdvancementDefinition>(
            Library->Resolve(UOGCharacterAdvancementDefinition::SystemId(),RuleId)):nullptr;
        if (!Rule || Rule->Operations.IsEmpty() || Rule->Operations.ContainsByPredicate(
            [](const auto& Operation){return Operation.Kind!=EOGCharacterAdvancementOperation::SkillInvention;}))
        { Error=TEXT("This inquiry admits actual native skill/passive construction, not speculative Class, Factor or physical development."); return false; }
        auto Outcome=MakeShared<FJsonObject>(); Outcome->SetStringField(TEXT("id"),Name);
        Outcome->SetStringField(TEXT("operator"),Node.Operator->OperatorId.ToString()); Outcome->SetStringField(TEXT("definition_id"),DefinitionId);
        Outcome->SetStringField(TEXT("source_event_id"),Development.SourceEventId.ToString()); Sources.AddUnique(Development.SourceEventId);
        bool Allowed=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Node.Operator->RequirementsJson,Step,Allowed,Error)) return false;
        FOGCharacterAdvancementQualification Qualification;
        if (Allowed && !FOGCharacterAdvancementService(Store,Host).Qualify(Development,Tick,Qualification,Error)) return false;
        Outcome->SetBoolField(TEXT("qualified_now"),Allowed && Qualification.bQualified);
        Outcome->SetStringField(TEXT("availability"),Allowed && Qualification.bQualified?TEXT("supported_current_construction"):TEXT("current_prerequisites_not_established"));
        // Unknown personal/World prerequisites do not become disclosed facts
        // because a compiler queried them. Return actual constructed mechanics
        // only after the real own-character qualification succeeds.
        if (Allowed && Qualification.bQualified)
        {
            FObject Actual; const TArray<TSharedPtr<FJsonValue>>* Inventions=nullptr;
            if (!Parse(Qualification.EvidenceJson,Actual,Error) ||
                !Actual->TryGetArrayField(TEXT("skill_inventions"),Inventions) || Inventions->Num()!=Rule->Operations.Num())
            { if (Error.IsEmpty()) Error=TEXT("The completed qualification did not retain every actual compiler output."); return false; }
            TArray<TSharedPtr<FJsonValue>> Constructions;
            for (const auto& Invention:*Inventions)
            {
                if (!Invention || Invention->Type!=EJson::Object) return false;
                const auto Item=Invention->AsObject(); const FObject* Compilation=nullptr;
                FObject Projection;
                if (!Item->TryGetObjectField(TEXT("compilation"),Compilation) ||
                    !FOGIntelligenceLearnedTechniqueContext::ProjectConstruction(*Compilation,D.MaximumDevelopmentEvidenceBytes,Projection,Error)) return false;
                Projection->SetStringField(TEXT("operation_id"),Item->GetStringField(TEXT("operation_id")));
                Projection->SetStringField(TEXT("grammar_id"),Item->GetStringField(TEXT("grammar_id")));
                Projection->SetStringField(TEXT("prospective_skill_id"),Item->GetStringField(TEXT("output_skill_id")));
                Constructions.Add(MakeShared<FJsonValueObject>(Projection));
            }
            Outcome->SetArrayField(TEXT("constructions"),Constructions);
        }
        Outcomes.Add(MakeShared<FJsonValueObject>(Outcome)); Evidence->SetArrayField(TEXT("candidates"),Outcomes);
        FTCHARToUTF8 Bytes(*Json(Evidence));
        if (Bytes.Length()>D.MaximumDevelopmentEvidenceBytes)
        { Error=TEXT("The construction inquiry exceeds its complete evidence grant."); return false; }
    }
    auto Feedback=MakeShared<FJsonObject>(); Feedback->SetStringField(TEXT("availability"),TEXT("current_qualification_evidence"));
    Feedback->SetBoolField(TEXT("is_conditional_simulation"),false); Feedback->SetObjectField(TEXT("construction_evidence"),Evidence);
    if (!RecordInquiryFeedback(Store,P,Result,State,TEXT("development"),Count+1,Tick,Request,Feedback,Sources,Error)) return false;
    bRetry=true; return true;
}

bool FOGIntelligenceService::EvaluateDomainInquiry(const FOGIntelligencePreparedJob& P,const FOGAsterionInvocationResult& Result,
    int64 Tick,bool& bHandled,bool& bRetry,FString& Error)
{
    bHandled=false; bRetry=false;
    if (!Result.bSucceeded || Result.bCancelled) return true;
    FObject Reply; const FObject* Output=nullptr; FString Schema;
    if (!Parse(Result.ReplyJson,Reply,Error) || !Reply->TryGetObjectField(TEXT("result"),Output)) return false;
    if (!(*Output)->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.intelligence-domain-inquiry.v1")) return true;
    bHandled=true; const auto Request=*Output;
    FObject State,Current; FOGWorldEvent Cause;
    if (!RevalidatePrepared(P,Tick,State,Current,Cause,Error)) return false;
    if (Terminal(State)) return true;
    const auto& D=*P.Definition; FString Stamp;
    if (!D.bAllowDomainInquiries || !Keys(Request,{TEXT("schema"),TEXT("job_id"),TEXT("context_stamp"),TEXT("candidates")},Error) ||
        Id(Request,TEXT("job_id"))!=P.JobId || !Request->TryGetStringField(TEXT("context_stamp"),Stamp) || Stamp!=P.ContextStamp)
    { if (Error.IsEmpty()) Error=TEXT("The Domain inquiry lacks its installed authority or exact request/context binding."); return false; }
    int64 Count=0; FString CountText; State->TryGetStringField(TEXT("domain_inquiry_count"),CountText);
    if (!CountText.IsEmpty() && (!LexTryParseString(Count,*CountText) || Count<0 || CountText!=LexToString(Count)))
    { Error=TEXT("The Domain construction inquiry history is invalid."); return false; }
    if (Count>=D.MaximumDomainInquiriesPerContext)
    { Error=TEXT("The responsibility exhausted its Domain inquiry grant for these unchanged circumstances."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Request->TryGetArrayField(TEXT("candidates"),Rows) || Rows->IsEmpty() || Rows->Num()>D.MaximumDomainCandidates)
    { Error=TEXT("The Domain inquiry exceeds its complete candidate grant."); return false; }
    auto Base=RuleContext(P.PerspectiveId,Cause,Tick,Current); Base.PackageHost=Host;
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,D.EligibilityJson,Base,Eligible,Error)) return false;
    if (!Eligible) { Error=TEXT("The current circumstances no longer admit this Domain construction responsibility."); return false; }
    auto Evidence=MakeShared<FJsonObject>(); Evidence->SetStringField(TEXT("schema"),TEXT("noworld.domain-candidate-evidence.v1"));
    Evidence->SetStringField(TEXT("kind"),TEXT("current_owned_concept_native_construction_qualification"));
    Evidence->SetBoolField(TEXT("acquisition_granted"),false); Evidence->SetBoolField(TEXT("commit_admission_complete"),false);
    Evidence->SetBoolField(TEXT("post_operation_availability_evaluated"),false); Evidence->SetBoolField(TEXT("combat_outcome_prediction"),false);
    TArray<TSharedPtr<FJsonValue>> Outcomes; TArray<FOGEntityId> Cores; TSet<FString> CandidateIds; int64 SelectedInputs=0;
    for (const auto& Value:*Rows)
    {
        if (!Value || Value->Type!=EJson::Object) { Error=TEXT("A Domain candidate must be a typed installed operator selection."); return false; }
        const auto Candidate=Value->AsObject(); FString Name;
        if (!Keys(Candidate,{TEXT("id"),TEXT("operator"),TEXT("bindings"),TEXT("party_bindings"),TEXT("content_bindings"),TEXT("technique_bindings"),TEXT("concept_bindings")},Error) ||
            !Candidate->TryGetStringField(TEXT("id"),Name) || !Token(Name) || CandidateIds.Contains(Name))
        { if (Error.IsEmpty()) Error=TEXT("Domain alternatives require distinct exact candidate identities."); return false; }
        CandidateIds.Add(Name);
        auto NodeObject=MakeShared<FJsonObject>(); NodeObject->Values=Candidate->Values; NodeObject->SetArrayField(TEXT("after"),{});
        auto Proposal=MakeShared<FJsonObject>(); Proposal->SetStringField(TEXT("schema"),TEXT("noworld.intelligence-proposal.v1"));
        Proposal->SetArrayField(TEXT("nodes"),{MakeShared<FJsonValueObject>(NodeObject)}); TArray<FPlanNode> Nodes;
        if (!Plan(Proposal,D,Current,Nodes,Error) || Nodes.Num()!=1) return false;
        const auto& Node=Nodes[0];
        if (Node.Operator->Effects.Num()!=1 || Node.Operator->Effects[0].Kind!=TEXT("domain_operation") || Node.Operator->ConceptSlots.IsEmpty())
        { Error=TEXT("Domain inquiry supports one actual Core construction operation with explicit owned Concept roles."); return false; }
        auto Step=Base; Step.Evidence=MakeShared<FJsonObject>(); Step.Facts=MakeShared<FJsonObject>(); Step.Facts->Values=Base.Facts->Values;
        for (const auto& Binding:Node.Bindings) Step.Bindings.Add(Binding.Key,Binding.Value);
        if (const auto* Subject=Step.Bindings.Find(TEXT("subject"))) Step.SubjectId=*Subject;
        if (const auto* Target=Step.Bindings.Find(TEXT("target"))) Step.TargetId=*Target;
        if (const auto* Location=Step.Bindings.Find(TEXT("location"))) Step.LocationId=*Location;
        if (const auto* Territory=Step.Bindings.Find(TEXT("territory"))) Step.TerritoryId=*Territory;
        TMap<FName,FOGContentId> Content; TMap<FName,TArray<FOGContentId>> ContentSequences;
        FObject ContentEvidence,TechniqueEvidence;
        if (!ResolveOperands(Store,Host,D,P.PerspectiveId,Node,Current,Step,Content,ContentSequences,ContentEvidence,TechniqueEvidence,Error)) return false;
        auto Receipt=MakeShared<FJsonObject>(); TArray<FOGWorldStrategicEventEffect> Effects;
        if (!ResolveEffects(Store,Node,Step,Content,ContentSequences,Effects,Receipt,Error)) return false;
        FObject Payload; if (!Parse(Effects[0].PayloadJson,Payload,Error)) return false;
        const auto Entity=[&](const TCHAR* Field)
        {
            FString Text; if (!Payload->TryGetStringField(Field,Text)) return FOGEntityId();
            return FOGStrategicRuleExecution::ResolveEntity(Text.StartsWith(TEXT("$"))?Text.Mid(1):Text,Step);
        };
        FOGDomainConceptConstructionRequest Construction; Construction.ActorId=P.PerspectiveId;
        Construction.CoreId=Entity(TEXT("core_id")); Construction.TargetId=Entity(TEXT("target_id"));
        Construction.RequestId=Stable(P.JobId.ToString()+TEXT(":domain-inquiry:")+P.ContextStamp+TEXT(":")+Node.Id);
        FString Operation;
        if (!Construction.CoreId.IsValid() || !Payload->TryGetStringField(TEXT("definition_id"),Operation) || !FOGContentId(Operation).IsValid() ||
            !Construction.ReadInputs(Payload,Error))
        { if (Error.IsEmpty()) Error=TEXT("The Domain inquiry requires its actual source operation and explicit Core Concept inputs."); return false; }
        Construction.OperationId=FOGContentId(Operation);
        const auto& CoreRows=Current->GetObjectField(TEXT("owned_domain_concepts"))->GetArrayField(TEXT("cores"));
        const auto* CoreRow=CoreRows.FindByPredicate([&](const auto& Core){return Id(Core->AsObject(),TEXT("core_id"))==Construction.CoreId;});
        if (!CoreRow) { Error=TEXT("The construction inquiry cannot inspect a Core outside current sovereign authority."); return false; }
        int64 Inputs=0;
        for (const auto& Pair:Construction.ConceptInputs) for (const auto& Concept:Pair.Value)
        {
            ++Inputs; bool Selected=false;
            for (const auto& Slot:Node.Operator->ConceptSlots)
                if (Node.Bindings.FindRef(Slot.CoreSlot)==Construction.CoreId && Node.ConceptBindings.FindChecked(Slot.Name).Contains(Concept)) Selected=true;
            if (!Selected) { Error=TEXT("The candidate construction attempted an input outside its exact selected Core Concept roles."); return false; }
        }
        if (Inputs>D.MaximumDomainSelectedInputs-SelectedInputs)
        { Error=TEXT("The Domain inquiry exceeds its complete selected-input work grant."); return false; }
        SelectedInputs+=Inputs;
        bool Allowed=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Node.Operator->RequirementsJson,Step,Allowed,Error)) return false;
        FOGDomainConceptConstruction Qualification;
        if (Allowed && !FOGDomainConceptSynthesisService::Review(Store,Host,Construction,Tick,Qualification,Error)) return false;
        auto Outcome=MakeShared<FJsonObject>(); Outcome->SetStringField(TEXT("id"),Name);
        Outcome->SetStringField(TEXT("operator"),Node.Operator->OperatorId.ToString()); Outcome->SetStringField(TEXT("core_id"),Construction.CoreId.ToString());
        Outcome->SetStringField(TEXT("operation_id"),Operation); Outcome->SetBoolField(TEXT("qualified_now"),Allowed && Qualification.bQualified);
        Outcome->SetStringField(TEXT("availability"),Allowed && Qualification.bQualified?TEXT("supported_current_construction"):TEXT("current_qualification_not_established"));
        if (Allowed && Qualification.bQualified)
        {
            // Return the real executable construction only after actual owned
            // qualification. Hidden predicates and their internal observations
            // do not become discovered knowledge through this inquiry channel.
            Outcome->SetStringField(TEXT("prospective_concept_id"),Qualification.ResultConcept.ConceptId.ToString());
            Outcome->SetNumberField(TEXT("grade"),Qualification.ResultConcept.Grade);
            Outcome->SetStringField(TEXT("constructor_id"),Qualification.Proof->GetStringField(TEXT("constructor_id")));
            Outcome->SetStringField(TEXT("recipe_hash"),Qualification.Proof->GetStringField(TEXT("recipe_hash")));
            const auto& Native=Qualification.Proof->GetObjectField(TEXT("construction_facts"))->GetObjectField(TEXT("native"));
            auto Mechanics=MakeShared<FJsonObject>();
            for (const auto& Pair:Native->Values)
                for (const TCHAR* Field:{TEXT("PowerId"),TEXT("StatEffects"),TEXT("RuleEffects"),TEXT("GrantedCapabilities"),
                    TEXT("RulerCommands"),TEXT("ConflictGroup"),TEXT("OverlapPolicy"),TEXT("Priority")})
                    if (Pair.Key.Equals(Field,ESearchCase::IgnoreCase)) { Mechanics->SetField(Pair.Key,Pair.Value); break; }
            Outcome->SetObjectField(TEXT("native_mechanics"),Mechanics);
            auto* Library=UOGDefinitionLibrary::Get(); const auto* Profile=Library?Cast<UOGDomainProfileDefinition>(Library->Resolve(
                UOGDomainProfileDefinition::SystemId(),FOGContentId((*CoreRow)->AsObject()->GetStringField(TEXT("profile_id"))))):nullptr;
            const auto* Source=Profile?Profile->Operations.FindByPredicate([&](const auto& Op){return Op.OperationId==Construction.OperationId;}):nullptr;
            if (!Source) { Error=TEXT("The qualified construction lost its actual paid operation source."); return false; }
            Outcome->SetStringField(TEXT("reserve_cost_exact"),LexToString(Source->ReserveCost));
            Outcome->SetBoolField(TEXT("allows_overdraw"),Source->bAllowOverdraw); Outcome->SetStringField(TEXT("overdraw_damage"),Source->OverdrawDamage.ToExactString());
            TArray<TSharedPtr<FJsonValue>> Costs;
            for (const auto& Cost:Source->ActorCosts)
            {
                auto Item=MakeShared<FJsonObject>(); Item->SetStringField(TEXT("resource_id"),Cost.ResourceId.ToString());
                Item->SetStringField(TEXT("amount_exact"),LexToString(Cost.Amount)); Costs.Add(MakeShared<FJsonValueObject>(Item));
            }
            Outcome->SetArrayField(TEXT("actor_costs"),Costs);
        }
        Cores.AddUnique(Construction.CoreId); Outcomes.Add(MakeShared<FJsonValueObject>(Outcome)); Evidence->SetArrayField(TEXT("candidates"),Outcomes);
        const FTCHARToUTF8 Bytes(*Json(Evidence));
        if (Bytes.Length()>D.MaximumDomainEvidenceBytes)
        { Error=TEXT("The Domain inquiry exceeds its complete evidence grant."); return false; }
    }
    auto Feedback=MakeShared<FJsonObject>(); Feedback->SetStringField(TEXT("availability"),TEXT("current_qualification_evidence"));
    Feedback->SetBoolField(TEXT("is_conditional_simulation"),false); Feedback->SetObjectField(TEXT("construction_evidence"),Evidence);
    if (!RecordInquiryFeedback(Store,P,Result,State,TEXT("domain"),Count+1,Tick,Request,Feedback,Cores,Error)) return false;
    bRetry=true; return true;
}

bool FOGIntelligenceService::Defer(const FOGIntelligencePreparedJob& P,const FOGAsterionInvocationResult& Result,
    int64 Tick,const FString& Reason,bool& bRetry,FString& Error,const FString& DeclinedFormalCandidate)
{
    bRetry=false;
    if (!Store.IsWriteTransactionActive()) { Error=TEXT("Intelligence deferral needs canonical transaction ownership."); return false; }
    FObject State; if (!Read(Store,P.JobId,TEXT("intelligence_job"),State,Error)) return false;
    if (Terminal(State)) return true;
    FString PreparedStamp,Grounding;
    if (!State->TryGetStringField(TEXT("context_stamp"),PreparedStamp) || PreparedStamp!=P.ContextStamp ||
        !State->TryGetStringField(TEXT("grounding_stamp"),Grounding) || Grounding!=P.GroundingStamp)
    { Error=TEXT("A superseded intelligence request cannot modify current reconsideration history."); return false; }
    State->SetStringField(TEXT("status"),TEXT("waiting")); State->SetStringField(TEXT("failure_reason"),Reason);
    State->SetStringField(TEXT("deferred_tick"),LexToString(Tick));
    if (Result.bSucceeded && P.Definition.IsValid())
    {
        FObject Reply; FString ParseError; const FObject* Proposal=nullptr;
        if (Parse(Result.ReplyJson,Reply,ParseError) && Reply->TryGetObjectField(TEXT("result"),Proposal))
        {
            FString Schema,Stamp;
            if ((*Proposal)->TryGetStringField(TEXT("schema"),Schema) && Schema==TEXT("noworld.intelligence-unavailable.v1") &&
                Id(*Proposal,TEXT("job_id"))==P.JobId && (*Proposal)->TryGetStringField(TEXT("context_stamp"),Stamp) && Stamp==P.ContextStamp)
            {
                // A missing learned competence is not a rejected creative plan.
                // Keep its actual analysis for later resumption, without spending
                // repeated replans or marking fictional execution as successful.
                State->SetObjectField(TEXT("unavailable_competence"),*Proposal);
                State->SetStringField(TEXT("unavailable_native_receipt_json"),Result.ReplyJson);
                return Store.UpsertEntity(P.JobId,TEXT("intelligence_job"),Tick,Json(State),Error);
            }
            if (!DeclinedFormalCandidate.IsEmpty())
            {
                const FObject* Proof=nullptr; FString Selected;
                if (!(*Proposal)->TryGetObjectField(TEXT("formal_evidence"),Proof) ||
                    !(*Proof)->TryGetStringField(TEXT("selected_candidate_id"),Selected) || Selected!=DeclinedFormalCandidate ||
                    Id(*Proposal,TEXT("job_id"))!=P.JobId || !(*Proposal)->TryGetStringField(TEXT("context_stamp"),Stamp) || Stamp!=P.ContextStamp)
                { Error=TEXT("A declined formal candidate lost its exact request."); return false; }
                TArray<TSharedPtr<FJsonValue>> Declined;
                const TArray<TSharedPtr<FJsonValue>>* Prior=nullptr;
                if (State->TryGetArrayField(TEXT("declined_formal_candidates"),Prior)) Declined=*Prior;
                if (!Declined.ContainsByPredicate([&](const auto& Item){return Item->AsString()==Selected;}))
                    Declined.Add(MakeShared<FJsonValueString>(Selected));
                State->SetArrayField(TEXT("declined_formal_candidates"),Declined);
            }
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
    using namespace OGMaterializedSource;
    Error.Reset();
    auto Cancelled=[&]()
    {
        if (!Cancellation->IsCancelled()) return false;
        Error=TEXT("Intelligence source materialization was cancelled.");
        return true;
    };
    auto CheckBytes=[&](const FString& Path,FString& Hash)
    {
        return FOGLocallyInstalledPackageProvider::HashFileSha256Cancellable(Path,Hash,Error,
            [&]{ return Cancellation->IsCancelled(); });
    };
    auto Copy=[&](FOGAsterionPinnedSource& Source)
    {
        if (Cancelled()) return false;
        const FString& Pin=Source.Sha256;
        if (Pin.Len()!=64)
        { Error=TEXT("Asterion source cache requires an exact SHA-256."); return false; }
        for (const TCHAR C:Pin)
            if (!((C>='0'&&C<='9')||(C>='a'&&C<='f')))
            { Error=TEXT("Asterion source cache requires an exact SHA-256."); return false; }
        // Keep the installed source lease while waiting. A second worker may
        // reuse a verified winner, never another worker's partial material.
        FPinClaim Claim(Pin);
        if (!Claim.Acquire(Cancelled) || Cancelled()) return false;
        auto& Files=IFileManager::Get();
        const FString Folder=OGMaterializedSource::Directory(Pin);
        FString PhysicalFolder;
        if (Inspect(Pin,FString())==EEntry::Missing) Files.MakeDirectory(*Folder,true);
        if (Inspect(Pin,FString(),&PhysicalFolder)!=EEntry::Directory)
        { Error=TEXT("The exact local Asterion cache directory is unavailable."); return false; }

        FString Winner;
        auto Consider=[&](const FString& Leaf)
        {
            if (Cancelled()) return false;
            const auto State=Inspect(Pin,Leaf);
            if (State==EEntry::Missing) return true;
            if (State!=EEntry::File)
            { Error=TEXT("An Asterion cache entry cannot be identified safely."); return false; }
            const FString Path=FPaths::Combine(Folder,Leaf);
            FString Hash;
            if (!CheckBytes(Path,Hash) || Cancelled()) return false;
            if (Hash==Pin && Inspect(Pin,Leaf)==EEntry::File) Winner=Path;
            return true;
        };
        if (!Consider(Primary())) return false;
        if (Winner.IsEmpty())
        {
            // A digest mismatch is not authority to replace any old bytes.
            // Reuse a previously published recovery before copying again,
            // including when the primary disappeared after a process death.
            TArray<FString> Candidates;
            Files.FindFiles(Candidates,*FPaths::Combine(Folder,TEXT("*.asterion")),true,false);
            Candidates.Sort();
            for (const FString& Leaf:Candidates)
            {
                if (!IsRecoveryName(Leaf)) continue;
                if (!Consider(Leaf)) return false;
                if (!Winner.IsEmpty()) break;
            }
        }
        if (!Winner.IsEmpty())
        {
            if (Cancelled()) return false;
            Source.Path=MoveTemp(Winner);
            return true;
        }
        if (Cancelled()) return false;
        // Only the retained input is authoritative. There is no recovery
        // from a neighboring revision, namespace or guessed package path.
        TUniquePtr<FArchive> Input(Files.CreateFileReader(*Source.Path));
        if (!Input || Input->TotalSize()<=0)
        { Error=TEXT("The retained Asterion source cannot be reopened."); return false; }
        int64 Remaining=Input->TotalSize();
        FCopySpace Space;
        if (!Space.Reserve(PhysicalFolder,static_cast<uint64>(Remaining)))
        { Error=TEXT("Local storage cannot safely retain this exact Asterion source."); return false; }
        const auto PrimaryState=Inspect(Pin,Primary());
        if (PrimaryState!=EEntry::Missing && PrimaryState!=EEntry::File)
        { Error=TEXT("The primary cache identity changed during recovery."); return false; }
        const FString Target=PrimaryState==EEntry::Missing?
            FString(Primary()):RecoveryName(FGuid::NewGuid());
        const FString Pending=FGuid::NewGuid().ToString(EGuidFormats::Digits).ToLower()+TEXT(".pending");
        const FString Temporary=FPaths::Combine(Folder,Pending);
        if (Inspect(Pin,Pending)!=EEntry::Missing || Inspect(Pin,Target)!=EEntry::Missing)
        { Error=TEXT("Asterion source materialization has no unused safe destination."); return false; }

        // This scope owns only its exclusive pending file. Never recycle,
        // delete or replace a retained original, prior recovery or cache hit.
        bool bOwnsPending=false;
        ON_SCOPE_EXIT
        {
            if (bOwnsPending && Inspect(Pin,Pending)==EEntry::File) Files.Delete(*Temporary,false,false);
        };
        TUniquePtr<FArchive> Output(Files.CreateFileWriter(*Temporary,FILEWRITE_NoReplaceExisting));
        if (!Output) { Error=TEXT("Cannot stage an installed Asterion source."); return false; }
        bOwnsPending=true;
        TArray<uint8> Buffer;
        Buffer.SetNumUninitialized(static_cast<int32>(FMath::Min<int64>(Remaining,1024*1024)));
        while (Remaining>0)
        {
            if (Cancelled()) return false;
            const int32 Count=static_cast<int32>(FMath::Min<int64>(Remaining,Buffer.Num()));
            Input->Serialize(Buffer.GetData(),Count);
            if (Input->IsError()) { Error=TEXT("The retained Asterion source could not be read completely."); return false; }
            Output->Serialize(Buffer.GetData(),Count);
            if (Output->IsError()) { Error=TEXT("The Asterion source could not be staged completely."); return false; }
            Remaining-=Count;
        }
        Output->Flush();
        const bool bOutputClosed=Output->Close(),bInputClosed=Input->Close();
        if (!bOutputClosed || !bInputClosed || Output->IsError() || Input->IsError())
        { Error=TEXT("Asterion source materialization did not close completely."); return false; }
        Output.Reset();
        Input.Reset();
        FString Hash;
        if (Cancelled() || Inspect(Pin,Pending)!=EEntry::File || !CheckBytes(Temporary,Hash) || Hash!=Pin)
        { if (Error.IsEmpty()) Error=TEXT("Materialized Asterion bytes differ from their admitted source hash."); return false; }
        if (Cancelled()) return false;
        const FString Destination=FPaths::Combine(Folder,Target);
        if (Inspect(Pin,Target)==EEntry::Missing && Files.Move(*Destination,*Temporary,false,false,false,true))
            bOwnsPending=false;
        // Even our own successful publication is not a cache hit until the
        // destination reopens under its exact registered digest. The physical
        // host checks the same file again immediately before native use.
        if (!Consider(Target) || Winner.IsEmpty() || Cancelled())
        { if (Error.IsEmpty()) Error=TEXT("The exact Asterion source cache could not be published safely."); return false; }
        Source.Path=MoveTemp(Winner);
        return true;
    };
    if (!Copy(Invocation.Source)) return false;
    for (auto& Dependency:Invocation.Dependencies) if (!Copy(Dependency)) return false;
    return true;
}
