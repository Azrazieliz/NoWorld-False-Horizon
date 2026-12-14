#include "World/OGCharacterWorldStateService.h"
#include "World/OGSharedWorldStateService.h"
#include "OGIndividualObservation.h"
#include "OGIndividualProvenance.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Intelligence/OGCombatCandidateEvaluation.h"
#include "Intelligence/OGIntelligenceContentAdmissionService.h"
#include "Intelligence/OGNarrativeBelief.h"
#include "Intelligence/OGGroundedKnowledge.h"
#include "Dom/JsonObject.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace OGKnowledge
{
FString Json(const TSharedPtr<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool Parse(const FString& Text,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) || !Out)
    { if (Error.IsEmpty()) Error=TEXT("Knowledge execution requires an unambiguous semantic object."); return false; }
    return true;
}
void Integer(const TSharedPtr<FJsonObject>& O,const TCHAR* K,int64 V) { O->SetStringField(K,LexToString(V)); }
bool Integer(const TSharedPtr<FJsonObject>& O,const TCHAR* K,int64& V,FString& Error)
{
    FString Text;
    if (O && O->TryGetStringField(K,Text) && LexTryParseString(V,*Text) && Text==LexToString(V)) return true;
    Error=FString::Printf(TEXT("Knowledge lifecycle lost exact integer %s."),K); return false;
}
FOGEntityId Id(const TSharedPtr<FJsonObject>& O,const TCHAR* K)
{ FString Text; FGuid G; return O && O->TryGetStringField(K,Text) && FGuid::Parse(Text,G)?FOGEntityId(G):FOGEntityId(); }
FString Hash(const FString& Text)
{
    FTCHARToUTF8 Bytes(*Text); FMD5 H; H.Update(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length());
    uint8 Digest[16]; H.Final(Digest); return BytesToHex(Digest,16);
}
FOGEntityId Stable(const FString& Text)
{ FGuid G; FGuid::ParseExact(Hash(Text),EGuidFormats::Digits,G); return FOGEntityId(G); }
FString Signature(const TSharedPtr<FJsonValue>& Value)
{
    if (!Value || Value->Type==EJson::Null) return TEXT("null;");
    if (Value->Type==EJson::String) { const auto S=Value->AsString(); return TEXT("s")+LexToString(S.Len())+TEXT(":")+S; }
    if (Value->Type==EJson::Number) return TEXT("n")+LexToString(Value->AsNumber())+TEXT(";");
    if (Value->Type==EJson::Boolean) return Value->AsBool()?TEXT("true;"):TEXT("false;");
    FString Result;
    if (Value->Type==EJson::Array)
    { Result=TEXT("["); for (const auto& Item:Value->AsArray()) Result+=Signature(Item); return Result+TEXT("]"); }
    auto O=Value->AsObject(); TArray<FString> Keys; O->Values.GetKeys(Keys); Keys.Sort();
    Result=TEXT("{");
    for (const auto& K:Keys) Result+=LexToString(K.Len())+TEXT(":")+K+Signature(O->Values.FindChecked(K));
    return Result+TEXT("}");
}
TSharedPtr<FJsonValue> Path(const TSharedPtr<FJsonObject>& O,const FString& At)
{
    if (At.IsEmpty()) return MakeShared<FJsonValueObject>(O);
    TArray<FString> Parts; At.ParseIntoArray(Parts,TEXT("."),false);
    TSharedPtr<FJsonValue> Value=MakeShared<FJsonValueObject>(O);
    for (const auto& Part:Parts)
    {
        if (!Value || Value->Type!=EJson::Object) return {};
        const auto* Found=Value->AsObject()->Values.Find(Part); if (!Found) return {}; Value=*Found;
    }
    return Value;
}
bool Read(IOGWorldStore& Store,const FOGEntityId& Entity,FName Required,bool& Found,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Entity,Found,Kind,State,Revision,Error)) return false;
    if (!Found) { Out=MakeShared<FJsonObject>(); return true; }
    if (Kind!=Required) { Error=TEXT("Knowledge lifecycle identity belongs to another canonical kind."); return false; }
    return Parse(State,Out,Error);
}
bool Exists(IOGWorldStore& Store,const FOGEntityId& Entity,FString& Error)
{
    bool Found=false; FName Kind; FString State; int64 Revision=0;
    if (!Entity.IsValid() || !Store.TryReadEntity(Entity,Found,Kind,State,Revision,Error) || !Found)
    { if (Error.IsEmpty()) Error=TEXT("Knowledge requires an actual persistent participant."); return false; }
    return true;
}
class Transaction
{
public:
    Transaction(IOGWorldStore& S,FString& E):Store(S),Error(E) { Open=Store.BeginTransaction(Error); }
    ~Transaction() { if (Open) { FString Ignored; Store.RollbackTransaction(Ignored); } }
    explicit operator bool() const { return Open; }
    bool Commit() { if (!Open || !Store.CommitTransaction(Error)) return false; Open=false; return true; }
private:
    IOGWorldStore& Store; FString& Error; bool Open=false;
};
template<class T> T* Definition(const FOGContentId& Id,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get(); auto* D=Library?Cast<T>(Library->Resolve(T::SystemId(),Id)):nullptr;
    if (!D || !D->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The exact authored knowledge mechanism is not installed."); return nullptr; }
    return D;
}
bool Source(IOGWorldStore& Store,const FOGEntityId& Id,int64 Tick,FOGWorldEvent& Event,FString& Error)
{
    bool Found=false;
    if (Tick<0 || !Store.TryReadWorldEvent(Id,Found,Event,Error) || !Found || Event.WorldTick<0 || Event.WorldTick>Tick)
    { if (Error.IsEmpty()) Error=TEXT("Knowledge needs an actual nonfuture canonical source receipt."); return false; }
    return true;
}
bool Emit(IOGWorldStore& Store,const FOGEntityId& EventId,FName Type,const FOGEntityId& Owner,
    const FOGEntityId& Subject,int64 Tick,const TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    FOGWorldEvent Event; Event.EventId=EventId; Event.EventType=Type; Event.PrimaryEntity=Owner;
    if (Subject.IsValid()) Event.RelatedEntities.Add(Subject);
    Event.WorldTick=Tick; Event.PayloadJson=Json(Payload);
    Event.bChronicleEligible=Type==TEXT("knowledge.belief_resolved") || Type==TEXT("memory.operation_resolved") ||
        Type==TEXT("knowledge.communication_received") || Type==TEXT("knowledge.communication_interrupted") ||
        Type==TEXT("knowledge.communication_uncomprehended");
    const TSharedPtr<FJsonObject>* Knowledge=nullptr; FString Key;
    if (Payload->TryGetObjectField(TEXT("knowledge_fact"),Knowledge) && Knowledge &&
        (*Knowledge)->TryGetStringField(TEXT("fact_key"),Key) &&
        (Key.Equals(TEXT("combat.model"),ESearchCase::IgnoreCase) || Key.Equals(TEXT("combat.report"),ESearchCase::IgnoreCase)))
        Event.bChronicleEligible=false;
    if (Type==TEXT("knowledge.communication_received") && Payload->TryGetStringField(TEXT("fact_key"),Key) &&
        (Key.Equals(TEXT("combat.model"),ESearchCase::IgnoreCase) || Key.Equals(TEXT("combat.report"),ESearchCase::IgnoreCase)))
        Event.bChronicleEligible=false;
    return Store.AppendWorldEvent(Event,Error);
}
bool Bps(int32 Value) { return Value>=0 && Value<=10000; }
void Reference(TArray<FOGDefinitionReference>& Out,FName System,const FOGContentId& Id)
{ if (Id.IsValid()) { FOGDefinitionReference Ref; Ref.System=System; Ref.Id=Id; Out.Add(Ref); } }
bool Policy(IOGWorldStore& Store,const FOGContentId& Id,FOGOptionalPackageHost* Host,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    const auto* D=Definition<UOGKnowledgeBeliefPolicyDefinition>(Id,Error); if (!D) return false;
    Out=MakeShared<FJsonObject>(); Out->SetStringField(TEXT("definition_id"),Id.ToString());
    Out->SetNumberField(TEXT("selection"),static_cast<uint8>(D->Selection));
    Out->SetNumberField(TEXT("conflict"),static_cast<uint8>(D->Conflict));
    Out->SetNumberField(TEXT("minimum_confidence"),D->MinimumEvidenceConfidenceBps);
    Out->SetNumberField(TEXT("disputed_confidence"),D->DisputedConfidenceBps);
    Out->SetStringField(TEXT("disputed_belief"),D->DisputedBeliefState.ToString());
    Out->SetStringField(TEXT("outdated_belief"),D->OutdatedBeliefState.ToString());
    Out->SetBoolField(TEXT("prefer_current"),D->bPreferCurrentEvidence);
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*const_cast<UOGKnowledgeBeliefPolicyDefinition*>(D),Host,Provenance,Error)) return false;
    Out->SetObjectField(TEXT("provenance"),Provenance); return true;
}
bool Context(IOGWorldStore& Store,const FOGEntityId& Actor,const FOGEntityId& Subject,
    int64 Tick,const TSharedPtr<FJsonObject>& Facts,FOGStrategicRuleContext& C,FString& Error)
{
    C={}; C.ActorId=Actor; C.SubjectId=Subject; C.TargetId=Subject; C.WorldTick=Tick;
    C.Facts=Facts; C.Evidence=MakeShared<FJsonObject>();
    bool Found=false; FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Actor,Found,Presence,Error)) return false;
    if (Found && Presence.UpdatedWorldTick<=Tick) C.LocationId=Presence.LocationId;
    return true;
}
bool SameLocation(IOGWorldStore& Store,const FOGEntityId& A,const FOGEntityId& B,int64 Tick,bool& Same,FString& Error)
{
    bool FA=false,FB=false; FOGWorldPresenceRecord PA,PB;
    if (!Store.TryReadWorldPresence(A,FA,PA,Error) || !Store.TryReadWorldPresence(B,FB,PB,Error)) return false;
    Same=FA && FB && PA.LocationId.IsValid() && PA.UpdatedWorldTick>=0 && PB.UpdatedWorldTick>=0 &&
        PA.UpdatedWorldTick<=Tick && PB.UpdatedWorldTick<=Tick && PA.LocationId==PB.LocationId;
    return true;
}
bool Proficiency(IOGWorldStore& Store,const FOGEntityId& Entity,const FOGContentId& Language,
    bool Written,int32 Minimum,int64 Tick,bool& Known,FString& Error)
{
    Known=false; TArray<FOGEntityLanguageRecord> Rows;
    if (!Store.ListEntityLanguages(Entity,Rows,Error)) return false;
    for (const auto& Row:Rows) if (Row.LanguageId==Language && Row.bHasObservedWorldTick && Row.ObservedWorldTick<=Tick)
        Known=(Written?Row.WrittenProficiencyBps:Row.SpokenProficiencyBps)>=Minimum;
    return true;
}
bool Comprehension(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& State,const FOGStrategicRuleContext& C,
    bool& Understood,FString& Error)
{
    Understood=true; if (!State->GetBoolField(TEXT("requires_language"))) return true;
    bool Materialized=false,Encoded=false;
    State->TryGetBoolField(TEXT("message_materialized"),Materialized);
    // Translation at arrival cannot create an assertion the speaker never
    // encoded. A genuine translation mechanism at send is already recorded.
    if (Materialized && (!State->TryGetBoolField(TEXT("encoded_at_send"),Encoded) || !Encoded))
    { Understood=false; return true; }
    bool Bypass=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,State->GetStringField(TEXT("translation_predicate")),C,Bypass,Error)) return false;
    if (Bypass) return true;
    const FOGContentId SourceLanguage(State->GetStringField(TEXT("source_language")));
    const FOGContentId RecipientLanguage(State->GetStringField(TEXT("recipient_language")));
    const bool Written=State->GetBoolField(TEXT("written"));
    const int32 SpeakerMinimum=static_cast<int32>(State->GetNumberField(TEXT("speaker_proficiency")));
    const int32 ListenerMinimum=static_cast<int32>(State->GetNumberField(TEXT("recipient_proficiency")));
    bool Speaker=false,Listener=false;
    if (Materialized) Speaker=Encoded;
    else if (!Proficiency(Store,C.ActorId,SourceLanguage,Written,SpeakerMinimum,C.WorldTick,Speaker,Error)) return false;
    if (!Proficiency(Store,C.TargetId,RecipientLanguage,Written,ListenerMinimum,C.WorldTick,Listener,Error)) return false;
    Understood=Speaker && Listener && SourceLanguage==RecipientLanguage;
    const auto Interpreter=C.Bindings.FindRef(TEXT("interpreter"));
    if (!Understood && Speaker && Listener && Interpreter.IsValid())
    {
        bool AtSender=Materialized && Written,AtRecipient=false,SourceKnown=false,TargetKnown=false;
        if ((!AtSender && !SameLocation(Store,Interpreter,C.ActorId,C.WorldTick,AtSender,Error)) ||
            !SameLocation(Store,Interpreter,C.TargetId,C.WorldTick,AtRecipient,Error) ||
            !Proficiency(Store,Interpreter,SourceLanguage,Written,SpeakerMinimum,C.WorldTick,SourceKnown,Error) ||
            !Proficiency(Store,Interpreter,RecipientLanguage,Written,ListenerMinimum,C.WorldTick,TargetKnown,Error)) return false;
        Understood=AtSender && AtRecipient && SourceKnown && TargetKnown;
    }
    return true;
}
TSharedPtr<FJsonObject> FactPayload(const FOGKnowledgeFactRecord& Fact,bool Accessible)
{
    auto O=MakeShared<FJsonObject>(); O->SetStringField(TEXT("owner_id"),Fact.OwnerEntityId.ToString());
    O->SetStringField(TEXT("subject_id"),Fact.SubjectEntityId.ToString()); O->SetStringField(TEXT("fact_key"),Fact.FactKey.ToString());
    O->SetStringField(TEXT("value_json"),Fact.ValueJson); O->SetStringField(TEXT("belief_state"),Fact.BeliefState.ToString());
    O->SetNumberField(TEXT("confidence_bps"),Fact.ConfidenceBps); O->SetStringField(TEXT("source_entity_id"),Fact.SourceEntityId.ToString());
    Integer(O,TEXT("learned_tick"),Fact.LearnedWorldTick); Integer(O,TEXT("updated_tick"),Fact.UpdatedWorldTick);
    Integer(O,TEXT("evidence_tick"),Fact.EvidenceWorldTick); O->SetStringField(TEXT("language_id"),Fact.LanguageContextId.ToString());
    O->SetBoolField(TEXT("accessible"),Accessible); return O;
}
// A start, an interruption and an untranslated message are not disclosures.
// Keep text, source beliefs and hidden causal ancestry in transmission state.
TSharedPtr<FJsonObject> ChannelNotice(const TSharedPtr<FJsonObject>& State,const FOGEntityId& Transmission)
{
    auto Notice=MakeShared<FJsonObject>();
    Notice->SetStringField(TEXT("transmission_id"),Transmission.ToString());
    Notice->SetStringField(TEXT("sender_id"),Id(State,TEXT("owner_id")).ToString());
    for (const TCHAR* Field:{TEXT("recipient_id"),TEXT("channel"),TEXT("status"),TEXT("created_tick"),
        TEXT("interruption_receipt_id"),TEXT("updated_tick")})
        if (const auto* Value=State->Values.Find(Field)) Notice->SetField(Field,*Value);
    return Notice;
}
bool DeliveryMatches(const FOGWorldEvent& Delivery,const TSharedPtr<FJsonObject>& Proof,
    const FOGEntityId& Transmission,const TSharedPtr<FJsonObject>& State,int64 Sent)
{
    const FName Type(*State->GetStringField(TEXT("delivery_receipt_type")));
    const auto Sender=Id(State,TEXT("owner_id")),Recipient=Id(State,TEXT("recipient_id")),Carrier=Id(State,TEXT("carrier_id"));
    const auto Names=[&](const FOGEntityId& Who)
    { return Who.IsValid() && (Delivery.PrimaryEntity==Who || Delivery.RelatedEntities.Contains(Who)); };
    if (!Type.IsNone() && Type!=Delivery.EventType) return false;
    if (Delivery.WorldTick<Sent || !Names(Recipient) ||
        (!Names(Transmission) && !Names(Carrier) && !(Delivery.WorldTick==Sent && Names(Sender)))) return false;
    // A real carrier may deliver a batch. An explicitly addressed receipt
    // for a different transmission can never unlock the rest of that batch.
    return (!Proof->HasField(TEXT("transmission_id")) || Id(Proof,TEXT("transmission_id"))==Transmission) &&
        (!Proof->HasField(TEXT("recipient_id")) || Id(Proof,TEXT("recipient_id"))==Recipient) &&
        (!Proof->HasField(TEXT("sender_id")) || Id(Proof,TEXT("sender_id"))==Sender) &&
        (!Proof->HasField(TEXT("carrier_id")) || Id(Proof,TEXT("carrier_id"))==Carrier);
}
// Keyset windows control resident work only. Every enrolled observer and
// every outstanding transmission can still react to the same receipt.
bool VisitKnowledgeRows(IOGWorldStore& Store,FName Kind,
    TFunctionRef<bool(const FOGEntityId&,bool&)> Visit,FString& Error)
{
    FOGEntityId After;
    for (;;)
    {
        TArray<FOGEntityId> Page; FOGEntityId Next;
        if (!Store.ListEntityIdsByKindPage(Kind,After,128,Page,Next,Error)) return false;
        for (const auto& Row:Page)
        {
            bool More=true;
            if (!Visit(Row,More)) return false;
            if (!More) return true;
        }
        if (!Next.IsValid()) return true;
        if (Page.IsEmpty() || Page.Last()!=Next || (After.IsValid() && Next.ToString()<=After.ToString()))
        { Error=TEXT("Knowledge identity paging failed to advance."); return false; }
        After=Next;
    }
}

// Cache subscriptions within this receipt only. Never cache an observer's
// perception or reuse authority across profile, content or clock changes.
struct FProfileSubscriptions
{
    explicit FProfileSubscriptions(FName InType):Type(InType) {}
    FName Type;
    TMap<FOGContentId,bool> Observations,Consolidation;

    template<class T> bool Select(const TSharedPtr<FJsonObject>& State,const TCHAR* Field,TMap<FOGContentId,bool>& Known,
        TArray<FOGContentId>& Matches,FString& Error)
    {
        const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
        if (!State->TryGetArrayField(Field,Items)) { Error=TEXT("Knowledge profile lost its enrolled rules."); return false; }
        for (const auto& Item:*Items)
        {
            if (!Item || Item->Type!=EJson::String) { Error=TEXT("Invalid knowledge subscription."); return false; }
            const FOGContentId IdOfRule(Item->AsString());
            if (!Known.Contains(IdOfRule))
            {
                const auto* Rule=Definition<T>(IdOfRule,Error); if (!Rule) return false;
                Known.Add(IdOfRule,Rule->SourceEventTypes.Contains(Type));
            }
            if (Known.FindChecked(IdOfRule)) Matches.Add(IdOfRule);
        }
        return true;
    }
    bool ReadRules(const TSharedPtr<FJsonObject>& State,TArray<FOGContentId>& Perceptions,bool& DirectReview,FString& Error)
    {
        TArray<FOGContentId> Triggers;
        if (!Select<UOGKnowledgeObservationDefinition>(State,TEXT("observation_rules"),Observations,Perceptions,Error) ||
            !Select<UOGSemanticMemoryOperationDefinition>(State,TEXT("consolidation_rules"),Consolidation,Triggers,Error)) return false;
        DirectReview=!Triggers.IsEmpty(); return true;
    }
};
bool ProfileMatches(IOGWorldStore& Store,const FOGEntityId& Runtime,const TSharedPtr<FJsonObject>& State,
    int64 Tick,FOGOptionalPackageHost* Host,FString& Error)
{
    FString Name; const auto Owner=Id(State,TEXT("owner_id"));
    if (!Owner.IsValid() || !State->TryGetStringField(TEXT("definition_id"),Name) ||
        Stable(TEXT("knowledge_profile:")+Owner.ToString()+TEXT(":")+Name)!=Runtime)
    { Error=TEXT("Knowledge profile identity differs from its enrolled individual."); return false; }
    auto* D=Definition<UOGKnowledgeProfileDefinition>(FOGContentId(Name),Error);
    FOGWorldEvent Start; TSharedPtr<FJsonObject> Original,Actual;
    if (!D || !Source(Store,Stable(TEXT("knowledge_profile_started:")+Runtime.ToString()),Tick,Start,Error) ||
        !Parse(Start.PayloadJson,Original,Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*D,Host,Actual,Error)) return false;
    auto Matches=[&](const TSharedPtr<FJsonObject>& Saved)
    {
        int64 Interval=0,Created=0; const TSharedPtr<FJsonObject>* Recorded=nullptr;
        FString Bound;
        if (Id(Saved,TEXT("owner_id"))!=Owner || !Saved->TryGetStringField(TEXT("definition_id"),Bound) || Bound!=Name ||
            !Integer(Saved,TEXT("review_interval"),Interval,Error) || Interval!=D->ReviewWorldTicks ||
            !Integer(Saved,TEXT("created_tick"),Created,Error) || Created!=Start.WorldTick ||
            !Saved->TryGetObjectField(TEXT("provenance"),Recorded) || !OGIndividualProvenance::Same(*Recorded,Actual)) return false;
        auto Ordered=[&](const TCHAR* Field,const auto& Rules)
        {
            const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
            if (!Saved->TryGetArrayField(Field,Items) || Items->Num()!=Rules.Num()) return false;
            for (int32 Index=0;Index<Items->Num();++Index)
                if (!(*Items)[Index] || (*Items)[Index]->Type!=EJson::String || (*Items)[Index]->AsString()!=Rules[Index].ToString()) return false;
            return true;
        };
        return Ordered(TEXT("observation_rules"),D->ObservationRules) && Ordered(TEXT("consolidation_rules"),D->ConsolidationRules);
    };
    if (Start.EventType!=TEXT("knowledge.profile_started") || Start.PrimaryEntity!=Owner ||
        !Start.RelatedEntities.Contains(Runtime) || !Matches(Original) || !Matches(State))
    { if (Error.IsEmpty()) Error=TEXT("Knowledge profile requires its original admitted observation and memory rules."); return false; }
    return true;
}
#include "OGKnowledgeReviewCauses.inl"

// A retained input can stay directly accessible after consolidation. It
// remains context for a later experience, but is not itself a new experience
// on every clock tick. Track actual resolved rule ancestry on the individual
// memory, not a population-wide history or a fabricated freshness score.
bool MemoryLineage(const TSharedPtr<FJsonObject>& State,TSet<FString>& Rules,FString& Error)
{
    FString Origin;
    if (State->TryGetStringField(TEXT("consolidation_rule"),Origin) && !Origin.IsEmpty()) Rules.Add(Origin);
    if (!State->HasField(TEXT("consolidation_lineage"))) return true;
    const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
    if (!State->TryGetArrayField(TEXT("consolidation_lineage"),Items)) { Error=TEXT("Invalid memory operation ancestry."); return false; }
    for (const auto& Item:*Items)
    {
        if (!Item || Item->Type!=EJson::String || Item->AsString().IsEmpty())
        { Error=TEXT("A semantic memory lost a contributing operation."); return false; }
        Rules.Add(Item->AsString());
    }
    return true;
}
void WriteLineage(const TSharedPtr<FJsonObject>& State,const TSet<FString>& Rules)
{
    TArray<FString> Ordered=Rules.Array(); Ordered.Sort(); TArray<TSharedPtr<FJsonValue>> Names;
    for (const auto& Rule:Ordered) Names.Add(MakeShared<FJsonValueString>(Rule));
    if (!Names.IsEmpty()) State->SetArrayField(TEXT("consolidation_lineage"),Names);
}
// A retained marker is not authority on its own. Reopen each distinct
// earlier review at most once per scan, then match the exact input identity.
bool ReviewedInput(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGEntityId& ReceiptId,const FString& Rule,
    const FOGEntityId& Input,int64 Tick,TMap<FOGEntityId,TSet<FOGEntityId>>& Verified,FString& Error)
{
    if (!Verified.Contains(ReceiptId))
    {
        FOGWorldEvent Event,Review; TSharedPtr<FJsonObject> State; FString Name; double Kind=0;
        const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
        if (!ReceiptId.IsValid() || !Source(Store,ReceiptId,Tick,Event,Error) ||
            Event.PrimaryEntity!=Owner || Event.EventType!=TEXT("memory.operation_resolved") ||
            !Parse(Event.PayloadJson,State,Error) || !State->TryGetStringField(TEXT("definition_id"),Name) || Name!=Rule ||
            !State->TryGetNumberField(TEXT("operation"),Kind) || Kind!=static_cast<uint8>(EOGMemoryOperation::Consolidate) ||
            !Source(Store,Id(State,TEXT("review_id")),Event.WorldTick,Review,Error) ||
            Review.EventType!=TEXT("knowledge.reviewed") || Review.PrimaryEntity!=Owner ||
            !State->TryGetArrayField(TEXT("input_memories"),Items))
        { if (Error.IsEmpty()) Error=TEXT("Prior automatic consolidation lost its canonical review."); return false; }
        auto& Ids=Verified.FindOrAdd(ReceiptId);
        for (const auto& Item:*Items)
        {
            if (!Item || Item->Type!=EJson::Object) { Error=TEXT("Invalid retained review input."); return false; }
            Ids.Add(Id(Item->AsObject(),TEXT("memory_id")));
        }
    }
    if (!Verified.FindChecked(ReceiptId).Contains(Input))
    { Error=TEXT("The retained review did not use this memory."); return false; }
    return true;
}
bool MemoryAccessible(IOGWorldStore& Store,const FOGEntityId& MemoryId,const FOGEntityId& Owner,
    const FOGEntityId& Subject,const FOGEntityId& Claim,const FOGEntityId& Belief,int64 Tick,bool& Accessible,FString& Error)
{
    Accessible=!MemoryId.IsValid();
    if (Accessible) return true; // this claim never had a memory dependency
    bool Found=false; FOGSemanticMemoryRecord Memory;
    if (!Store.TryReadSemanticMemory(MemoryId,Found,Memory,Error)) return false;
    if (!Found || Memory.MemoryId!=MemoryId || Memory.OwnerEntityId!=Owner || Memory.SubjectEntityId!=Subject) return true;
    TSharedPtr<FJsonObject> State; if (!Parse(Memory.StateJson,State,Error)) return false;
    FString Access;
    if (Id(State,TEXT("claim_id"))!=Claim || Id(State,TEXT("belief_id"))!=Belief ||
        !State->TryGetStringField(TEXT("access_state"),Access) ||
        (Access!=TEXT("accessible") && Access!=TEXT("consolidated"))) return true;
    int64 Changed=0;
    if (!Integer(State,TEXT("updated_tick"),Changed,Error)) return false;
    if (Changed<0 || Changed>Tick || !Memory.SourceEventId.IsValid()) return true;
    FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(Memory.SourceEventId,Found,Event,Error)) return false;
    Accessible=Found && Event.WorldTick>=0 && Event.WorldTick<=Changed;
    return true;
}
bool TurnBoundary(FName Type)
{
    return Type==TEXT("combat.encounter_started") || Type==TEXT("combat.turn_action_resolved") ||
        Type==TEXT("combat.ruler_command") || Type==TEXT("combat.native_fields_observed") ||
        Type==TEXT("combat.earned_kits_admitted") || Type==TEXT("combat.world_mode_changed");
}
FOGEntityId TurnClaim(const FOGEntityId& Runtime,const FOGContentId& Rule,const FOGEntityId& Receipt)
{
    return Stable(TEXT("knowledge_turn_claim:")+Runtime.ToString()+TEXT(":")+Rule.ToString()+TEXT(":")+Receipt.ToString());
}
bool AddClaim(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGEntityId& Subject,FName Key,
    const FOGEntityId& SourceEntity,const FOGEntityId& SourceEvent,const FOGEntityId& RootSource,const FOGContentId& Rule,
    const TSharedPtr<FJsonObject>& Value,FName Belief,int32 Confidence,int32 Priority,int64 Lifetime,
    const TSharedPtr<FJsonObject>& BeliefPolicy,const FOGContentId& MemoryType,int32 Salience,
    const FOGContentId& Language,int64 Tick,bool& Changed,FString& Error,const FOGEntityId& TurnProfile=FOGEntityId())
{
    Changed=false;
    const auto BeliefId=Stable(TEXT("knowledge_belief:")+Owner.ToString()+TEXT(":")+Key.ToString()+TEXT(":")+Subject.ToString());
    const auto ClaimId=TurnProfile.IsValid()?TurnClaim(TurnProfile,Rule,RootSource):
        Stable(TEXT("knowledge_claim:")+BeliefId.ToString()+TEXT(":")+RootSource.ToString()+TEXT(":")+Rule.ToString()+TEXT(":")+Signature(MakeShared<FJsonValueObject>(Value)));
    bool Found=false; TSharedPtr<FJsonObject> Existing;
    if (!Read(Store,ClaimId,TEXT("knowledge_claim"),Found,Existing,Error)) return false;
    if (Found) return true; // Repeated reports of one source never create independent evidence.
    FOGWorldEvent RootReceipt;
    if (!Source(Store,RootSource,Tick,RootReceipt,Error)) return false;
    const int64 EvidenceTick=RootReceipt.WorldTick;
    if (Lifetime<0 || (Lifetime>0 && Lifetime>MAX_int64-EvidenceTick)) { Error=TEXT("Knowledge evidence age exceeds canonical time."); return false; }
    auto Claim=MakeShared<FJsonObject>(); Claim->SetStringField(TEXT("owner_id"),Owner.ToString());
    Claim->SetStringField(TEXT("subject_id"),Subject.ToString()); Claim->SetStringField(TEXT("fact_key"),Key.ToString());
    Claim->SetObjectField(TEXT("value"),Value); Claim->SetStringField(TEXT("value_key"),Hash(Signature(MakeShared<FJsonValueObject>(Value))));
    Claim->SetStringField(TEXT("belief_state"),Belief.ToString()); Claim->SetNumberField(TEXT("confidence"),Confidence);
    Claim->SetNumberField(TEXT("priority"),Priority); Claim->SetStringField(TEXT("source_entity_id"),SourceEntity.ToString());
    Claim->SetStringField(TEXT("source_event_id"),SourceEvent.ToString()); Claim->SetStringField(TEXT("root_source_event_id"),RootSource.ToString());
    Claim->SetStringField(TEXT("rule_id"),Rule.ToString()); Claim->SetStringField(TEXT("language_id"),Language.ToString());
    if (TurnProfile.IsValid()) Claim->SetStringField(TEXT("turn_observer_id"),TurnProfile.ToString());
    Integer(Claim,TEXT("learned_tick"),Tick); Integer(Claim,TEXT("evidence_tick"),EvidenceTick);
    Integer(Claim,TEXT("expires_tick"),Lifetime>0?EvidenceTick+Lifetime:-1);
    if (MemoryType.IsValid())
    {
        FOGSemanticMemoryRecord Memory; Memory.MemoryId=Stable(TEXT("knowledge_memory:")+ClaimId.ToString());
        Memory.OwnerEntityId=Owner; Memory.SubjectEntityId=Subject; Memory.SourceEventId=SourceEvent;
        Memory.MemoryTypeId=MemoryType; Memory.SalienceBps=Salience;
        auto Meaning=MakeShared<FJsonObject>(); Meaning->SetStringField(TEXT("claim_id"),ClaimId.ToString());
        Meaning->SetStringField(TEXT("belief_id"),BeliefId.ToString()); Meaning->SetStringField(TEXT("fact_key"),Key.ToString());
        if (TurnProfile.IsValid())
        {
            // Remember the witnessed decision, not a second resident copy of
            // the replay checkpoint or a backdoor around fact accessibility.
            auto Personal=MakeShared<FJsonObject>();
            Personal->SetStringField(TEXT("battle_id"),Subject.ToString());
            Personal->SetStringField(TEXT("decision_receipt_id"),SourceEvent.ToString());
            Personal->SetStringField(TEXT("observation_rule_id"),Rule.ToString());
            Meaning->SetObjectField(TEXT("semantic_value"),Personal);
        }
        else Meaning->SetObjectField(TEXT("semantic_value"),Value);
        Meaning->SetStringField(TEXT("access_state"),TEXT("accessible"));
        if (RootReceipt.EventType==TEXT("memory.operation_resolved"))
        {
            TSharedPtr<FJsonObject> Mechanic; TSet<FString> Lineage;
            if (!Parse(RootReceipt.PayloadJson,Mechanic,Error) || !MemoryLineage(Mechanic,Lineage,Error)) return false;
            WriteLineage(Meaning,Lineage);
        }
        Integer(Meaning,TEXT("updated_tick"),Tick); Memory.StateJson=Json(Meaning);
        if (!Store.UpsertSemanticMemory(Memory,Tick,Error)) return false;
        Claim->SetStringField(TEXT("memory_id"),Memory.MemoryId.ToString());
    }
    if (!Store.UpsertEntity(ClaimId,TEXT("knowledge_claim"),Tick,Json(Claim),Error)) return false;
    TSharedPtr<FJsonObject> Index;
    if (!Read(Store,BeliefId,TEXT("knowledge_belief"),Found,Index,Error)) return false;
    TArray<TSharedPtr<FJsonValue>> Claims; const TArray<TSharedPtr<FJsonValue>>* Previous=nullptr;
    if (Index->TryGetArrayField(TEXT("claims"),Previous)) Claims=*Previous;
    if (TurnProfile.IsValid())
    {
        // A newly perceived decision boundary supersedes this same source's
        // live snapshot, not any other testimony or personal memory. Keeping
        // all checkpoints in the active conflict set would compare unrelated
        // turns as contradictory accounts, including multiple turns per tick.
        const TSharedPtr<FJsonObject>* Earlier=nullptr;
        auto Current=MakeShared<FJsonObject>();
        if (Index->TryGetObjectField(TEXT("current_turn_views"),Earlier)) Current->Values=(*Earlier)->Values;
        const FString Channel=TurnProfile.ToString()+TEXT(":")+Rule.ToString();
        if (Current->HasField(Channel))
        {
            const auto OldId=Id(Current, *Channel);
            bool PriorFound=false; TSharedPtr<FJsonObject> Prior;
            if (!OldId.IsValid() || !Read(Store,OldId,TEXT("knowledge_claim"),PriorFound,Prior,Error) || !PriorFound ||
                Id(Prior,TEXT("owner_id"))!=Owner || Id(Prior,TEXT("subject_id"))!=Subject ||
                Id(Prior,TEXT("turn_observer_id"))!=TurnProfile || Prior->GetStringField(TEXT("rule_id"))!=Rule.ToString() ||
                Prior->GetStringField(TEXT("fact_key"))!=Key.ToString() ||
                TurnClaim(TurnProfile,Rule,Id(Prior,TEXT("root_source_event_id")))!=OldId ||
                Claims.RemoveAll([&](const auto& Row){return Row && Row->Type==EJson::String && Row->AsString()==OldId.ToString();})!=1)
            { if (Error.IsEmpty()) Error=TEXT("The previous Turn perception lost its original custody."); return false; }
        }
        Current->SetStringField(Channel,ClaimId.ToString());
        Index->SetObjectField(TEXT("current_turn_views"),Current);
    }
    Claims.Add(MakeShared<FJsonValueString>(ClaimId.ToString())); Index->SetArrayField(TEXT("claims"),Claims);
    Index->SetStringField(TEXT("owner_id"),Owner.ToString()); Index->SetStringField(TEXT("subject_id"),Subject.ToString());
    Index->SetStringField(TEXT("fact_key"),Key.ToString()); Index->SetObjectField(TEXT("policy"),BeliefPolicy);
    if (!Found) { Integer(Index,TEXT("created_tick"),Tick); Integer(Index,TEXT("sequence"),0); }
    if (!Store.UpsertEntity(BeliefId,TEXT("knowledge_belief"),Tick,Json(Index),Error)) return false;
    int64 Next=-1;
    if (!FOGCharacterWorldStateService(Store).AdvanceKnowledgeBelief(BeliefId,Tick,Next,Error)) return false;
    Changed=true; return true;
}
}

using namespace OGKnowledge;

namespace OGKnowledge
{
bool SemanticObservation(const UOGKnowledgeObservationDefinition& D,const TSharedPtr<FJsonObject>& Instruction,
    FOGContentId& Descriptor,FString& System,FString& Error)
{
    Descriptor={}; System.Reset(); FString Schema,Name;
    if (!D.bUseAuthoredPerception || !Instruction || !Instruction->TryGetStringField(TEXT("schema"),Schema) ||
        Schema!=TEXT("noworld.observed-semantic-content.v1")) return true;
    if (Instruction->Values.Num()!=3 || !Instruction->TryGetStringField(TEXT("descriptor_id"),Name) ||
        !FOGContentId(Name).IsValid() || !Instruction->TryGetStringField(TEXT("definition_system"),System) ||
        System.IsEmpty() || System.Len()>=NAME_SIZE || !D.CompleteTurnPerceptionCapability.IsNone() ||
        D.SourceValuePath.IsEmpty() || D.SourceValuePath.StartsWith(TEXT(".")) || D.SourceValuePath.EndsWith(TEXT(".")) ||
        D.SourceValuePath.Contains(TEXT("..")) || (!D.bRequireDirectWitness && D.WitnessEntityPath.IsEmpty()) ||
        D.FactKey==TEXT("combat.model") || OGNarrativeBelief::Statement(D.FactKey) ||
        D.FactKey==FOGSharedWorldStateService::LocationKnowledgeFactKey())
    { Error=TEXT("Semantic observation needs a witnessed definition field and an exact discoverable descriptor."); return false; }
    Descriptor=FOGContentId(Name); return true;
}
}

bool UOGKnowledgeBeliefPolicyDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.IsEmpty() || !Bps(MinimumEvidenceConfidenceBps) ||
        !Bps(DisputedConfidenceBps) || DisputedBeliefState.IsNone() || OutdatedBeliefState.IsNone())
    { Error=TEXT("Belief reconciliation requires sourced explicit evidence and uncertainty policy."); return false; }
    return true;
}
bool UOGKnowledgeObservationDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (TurnObservationBytes<0 || TurnObservationExpansionUnits<0 ||
        (!CompleteTurnPerceptionCapability.IsNone() && (FactKey!=TEXT("combat.model") ||
        SubjectField!=TEXT("battle_id") || !SourceValuePath.IsEmpty() || bUseAuthoredPerception ||
        !bRequireDirectWitness || !WitnessEntityPath.IsEmpty() ||
        SourceEventTypes.ContainsByPredicate([](FName Type){return !OGKnowledge::TurnBoundary(Type);}))))
    { Error=TEXT("Complete Turn perception must be a personal, source-authorized current encounter observation."); return false; }
    TSharedPtr<FJsonObject> Perceived;
    if (System!=SystemId() || OriginalSourceReference.IsEmpty() || SourceEventTypes.IsEmpty() ||
        SourceEventTypes.Contains(NAME_None) || FactKey.IsNone() || !BeliefPolicyId.IsValid() || BeliefState.IsNone() ||
        !Bps(ConfidenceBps) || !Bps(MemorySalienceBps) || CurrentEvidenceWorldTicks<0 ||
        !FOGStrategicRuleExecution::ValidatePredicate(PerceptionEligibilityJson,Error) ||
        (bUseAuthoredPerception && !Parse(PerceivedValueJson,Perceived,Error)))
    { if (Error.IsEmpty()) Error=TEXT("Observation needs actual event kinds, perception conditions and an authored epistemic result."); return false; }
    FOGContentId Descriptor; FString SourceSystem;
    return SemanticObservation(*this,Perceived,Descriptor,SourceSystem,Error);
}
void UOGKnowledgeObservationDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    Reference(Out,UOGKnowledgeBeliefPolicyDefinition::SystemId(),BeliefPolicyId);
    TSharedPtr<FJsonObject> Instruction; FOGContentId Descriptor; FString SourceSystem,Ignored;
    if (bUseAuthoredPerception && Parse(PerceivedValueJson,Instruction,Ignored) &&
        SemanticObservation(*this,Instruction,Descriptor,SourceSystem,Ignored) && Descriptor.IsValid())
        Reference(Out,UOGIntelligenceContentDefinition::DefinitionSystem(),Descriptor);
}
bool UOGKnowledgeObservationDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!Super::ValidateResolvedReferences(Resolve,Error)) return false;
    if (!bUseAuthoredPerception) return true;
    TSharedPtr<FJsonObject> Instruction; FOGContentId Descriptor; FString SourceSystem;
    if (!Parse(PerceivedValueJson,Instruction,Error) || !SemanticObservation(*this,Instruction,Descriptor,SourceSystem,Error)) return false;
    if (!Descriptor.IsValid()) return true;
    const auto* Target=Cast<UOGIntelligenceContentDefinition>(Resolve(UOGIntelligenceContentDefinition::DefinitionSystem(),Descriptor));
    if (!Target || Target->DefinitionId!=Descriptor || !Target->DiscoveryFactKeys.Contains(FactKey) ||
        !Target->Subject.System.ToString().Equals(SourceSystem,ESearchCase::CaseSensitive) ||
        (Target->Subject.System==SystemId() && Target->Subject.Id==DefinitionId))
    { Error=TEXT("The observation and semantic source do not authorize the same discovery."); return false; }
    return true;
}
bool UOGKnowledgeCommunicationDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    TSharedPtr<FJsonObject> Distortion;
    if (System!=SystemId() || OriginalSourceReference.IsEmpty() || Channel.IsNone() || DeliveryWorldTicks<0 || DeliveryDeadlineWorldTicks<0 ||
        !RecipientBeliefPolicyId.IsValid() || ReceivedBeliefState.IsNone() || !Bps(ReceivedConfidenceBps) ||
        !Bps(MemorySalienceBps) || CurrentEvidenceWorldTicks<0 || !Bps(MinimumSpeakerProficiencyBps) || !Bps(MinimumRecipientProficiencyBps) ||
        (bRequiresLanguage && (!SourceLanguageId.IsValid() || !RecipientLanguageId.IsValid())) ||
        !FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error) ||
        !FOGStrategicRuleExecution::ValidatePredicate(DeliveryEligibilityJson,Error) ||
        !FOGStrategicRuleExecution::ValidatePredicate(InterruptionEligibilityJson,Error) ||
        !FOGStrategicRuleExecution::ValidatePredicate(TranslationEligibilityJson,Error) ||
        (bAuthorDistortedAssertion && !Parse(DistortedAssertionJson,Distortion,Error)))
    { if (Error.IsEmpty()) Error=TEXT("Communication requires an authored channel, real language law, timing and received-belief policy."); return false; }
    for (const auto& Cost:Costs) if (!Cost.ResourceId.IsValid() || Cost.Amount<0)
    { Error=TEXT("Communication resource requirements are invalid."); return false; }
    return true;
}
void UOGKnowledgeCommunicationDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{ Super::CollectRequiredDefinitions(Out); Reference(Out,UOGKnowledgeBeliefPolicyDefinition::SystemId(),RecipientBeliefPolicyId); }
bool UOGSemanticMemoryOperationDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    TSharedPtr<FJsonObject> Meaning;
    if (System!=SystemId() || OriginalSourceReference.IsEmpty() || !Bps(OutputSalienceBps) ||
        (Operation!=EOGMemoryOperation::Consolidate && SourceEventTypes.IsEmpty()) ||
        ((Operation==EOGMemoryOperation::Consolidate || Operation==EOGMemoryOperation::Revise) && !OutputMemoryTypeId.IsValid()) ||
        !FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error) || !Parse(SemanticStateJson,Meaning,Error))
    { if (Error.IsEmpty()) Error=TEXT("Memory change requires a sourced meaningful mechanism and semantic result."); return false; }
    return true;
}
bool UOGKnowledgeProfileDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.IsEmpty() || ReviewWorldTicks<0 || (ObservationRules.IsEmpty() && ConsolidationRules.IsEmpty()))
    { Error=TEXT("An individual knowledge profile must provide meaningful sourced observation or consolidation rules."); return false; }
    for (const auto& Id:ObservationRules) if (!Id.IsValid()) return false;
    for (const auto& Id:ConsolidationRules) if (!Id.IsValid()) return false;
    return true;
}
void UOGKnowledgeProfileDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Id:ObservationRules) Reference(Out,UOGKnowledgeObservationDefinition::SystemId(),Id);
    for (const auto& Id:ConsolidationRules) Reference(Out,UOGSemanticMemoryOperationDefinition::SystemId(),Id);
}
bool UOGKnowledgeProfileDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    bool HasTrigger=ReviewWorldTicks>0 || !ObservationRules.IsEmpty();
    for (const auto& Id:ConsolidationRules)
    {
        const auto* Rule=Cast<UOGSemanticMemoryOperationDefinition>(Resolve(UOGSemanticMemoryOperationDefinition::SystemId(),Id));
        if (!Rule || Rule->Operation!=EOGMemoryOperation::Consolidate)
        { Error=TEXT("Automatic knowledge review must reference actual semantic consolidation rules."); return false; }
        HasTrigger|=!Rule->SourceEventTypes.IsEmpty();
    }
    if (!HasTrigger) { Error=TEXT("An active knowledge profile needs an authored observation, causal event or review deadline."); return false; }
    return true;
}

bool FOGCharacterWorldStateService::AdvanceKnowledgeBelief(const FOGEntityId& BeliefId,int64 Tick,int64& Next,FString& Error)
{
    Next=-1; Transaction Tx(Store,Error); if (!Tx) return false;
    bool Found=false; TSharedPtr<FJsonObject> Index;
    if (!Read(Store,BeliefId,TEXT("knowledge_belief"),Found,Index,Error) || !Found) return false;
    const auto Owner=Id(Index,TEXT("owner_id")),Subject=Id(Index,TEXT("subject_id"));
    const FName Key(*Index->GetStringField(TEXT("fact_key")));
    const auto Policy=Index->GetObjectField(TEXT("policy"));
    struct Evidence { FOGEntityId Id; TSharedPtr<FJsonObject> State; int64 Learned=0; bool Current=true; };
    TArray<Evidence> Eligible; bool AnyCurrent=false;
    for (const auto& Value:Index->GetArrayField(TEXT("claims")))
    {
        FGuid G; if (!FGuid::Parse(Value->AsString(),G)) return false;
        Evidence E; E.Id=FOGEntityId(G);
        if (!Read(Store,E.Id,TEXT("knowledge_claim"),Found,E.State,Error) || !Found ||
            !Integer(E.State,TEXT("learned_tick"),E.Learned,Error)) return false;
        if (E.Learned>Tick) continue;
        bool Accessible=false;
        if (Id(E.State,TEXT("owner_id"))!=Owner || Id(E.State,TEXT("subject_id"))!=Subject ||
            E.State->GetStringField(TEXT("fact_key"))!=Key.ToString() ||
            (E.State->HasField(TEXT("memory_id")) && !Id(E.State,TEXT("memory_id")).IsValid()))
        { Error=TEXT("A belief no longer owns its exact knowledge claim or memory link."); return false; }
        if (!MemoryAccessible(Store,Id(E.State,TEXT("memory_id")),Owner,Subject,E.Id,BeliefId,Tick,Accessible,Error)) return false;
        if (!Accessible || E.State->GetNumberField(TEXT("confidence"))<Policy->GetNumberField(TEXT("minimum_confidence"))) continue;
        int64 Expires=-1; if (!Integer(E.State,TEXT("expires_tick"),Expires,Error)) return false;
        E.Current=Expires<0 || Tick<Expires; AnyCurrent|=E.Current;
        if (Expires>Tick) Next=Next<0?Expires:FMath::Min(Next,Expires);
        Eligible.Add(MoveTemp(E));
    }
    if (AnyCurrent && Policy->GetBoolField(TEXT("prefer_current"))) Eligible.RemoveAll([](const auto& E){return !E.Current;});
    const auto Selection=static_cast<EOGBeliefSelection>(static_cast<uint8>(Policy->GetNumberField(TEXT("selection"))));
    Eligible.Sort([&](const Evidence& A,const Evidence& B)
    {
        if (Selection==EOGBeliefSelection::EvidencePriority && A.State->GetNumberField(TEXT("priority"))!=B.State->GetNumberField(TEXT("priority")))
            return A.State->GetNumberField(TEXT("priority"))>B.State->GetNumberField(TEXT("priority"));
        if (Selection==EOGBeliefSelection::HighestConfidence && A.State->GetNumberField(TEXT("confidence"))!=B.State->GetNumberField(TEXT("confidence")))
            return A.State->GetNumberField(TEXT("confidence"))>B.State->GetNumberField(TEXT("confidence"));
        if (A.Learned!=B.Learned) return A.Learned>B.Learned;
        return A.Id.ToString()<B.Id.ToString();
    });
    bool PreviousFound=false; FOGKnowledgeFactRecord Previous;
    if (!Store.TryReadKnowledgeFact(Owner,Key,Subject,PreviousFound,Previous,Error)) return false;
    if (PreviousFound && Previous.UpdatedWorldTick>Tick) { Error=TEXT("Belief reconciliation cannot replace a later retained observation."); return false; }
    TSet<FString> Meanings;
    for (const auto& E:Eligible) Meanings.Add(E.State->GetStringField(TEXT("value_key")));
    FOGKnowledgeFactRecord Fact=Previous; Fact.OwnerEntityId=Owner; Fact.SubjectEntityId=Subject; Fact.FactKey=Key;
    Fact.LearnedWorldTick=PreviousFound?Previous.LearnedWorldTick:Tick; Fact.UpdatedWorldTick=Tick;
    Fact.bHasEvidenceWorldTick=true; Fact.EvidenceWorldTick=Tick;
    const Evidence* Chosen=Eligible.IsEmpty()?nullptr:&Eligible[0];
    bool Accessible=Chosen!=nullptr;
    const auto Conflict=static_cast<EOGBeliefConflict>(static_cast<uint8>(Policy->GetNumberField(TEXT("conflict"))));
    if (Meanings.Num()>1 && Conflict==EOGBeliefConflict::RetainPreviousBelief && PreviousFound)
    {
        for (const auto& E:Eligible)
            if (Json(E.State->GetObjectField(TEXT("value")))==Previous.ValueJson) { Chosen=&E; break; }
    }
    if (Chosen)
    {
        Fact.ValueJson=Json(Chosen->State->GetObjectField(TEXT("value"))); Fact.SourceEntityId=Id(Chosen->State,TEXT("source_entity_id"));
        Fact.LanguageContextId=FOGContentId(Chosen->State->GetStringField(TEXT("language_id")));
        Fact.BeliefState=FName(*Chosen->State->GetStringField(TEXT("belief_state")));
        Fact.ConfidenceBps=static_cast<int32>(Chosen->State->GetNumberField(TEXT("confidence")));
        if (!Integer(Chosen->State,TEXT("evidence_tick"),Fact.EvidenceWorldTick,Error)) return false;
        if (!Chosen->Current) Fact.BeliefState=FName(*Policy->GetStringField(TEXT("outdated_belief")));
        if (Meanings.Num()>1 && Conflict==EOGBeliefConflict::MarkDisputed)
        { Fact.BeliefState=FName(*Policy->GetStringField(TEXT("disputed_belief"))); Fact.ConfidenceBps=static_cast<int32>(Policy->GetNumberField(TEXT("disputed_confidence"))); }
    }
    else
    {
        if (!PreviousFound) { Integer(Index,TEXT("next_due_tick"),Next); return Store.UpsertEntity(BeliefId,TEXT("knowledge_belief"),Tick,Json(Index),Error) && Tx.Commit(); }
        Fact.BeliefState=TEXT("unavailable"); Fact.ConfidenceBps=0;
    }
    const auto Selected=Chosen?Chosen->Id:FOGEntityId();
    if (!PreviousFound || Fact.ValueJson!=Previous.ValueJson || Fact.BeliefState!=Previous.BeliefState ||
        Fact.ConfidenceBps!=Previous.ConfidenceBps || Id(Index,TEXT("selected_claim_id"))!=Selected)
    {
        int64 Sequence=0; if (!Integer(Index,TEXT("sequence"),Sequence,Error) || Sequence==MAX_int64) return false;
        Fact.SourceEventId=Stable(BeliefId.ToString()+TEXT(":resolution:")+LexToString(Sequence));
        auto Payload=MakeShared<FJsonObject>(); Payload->SetObjectField(TEXT("knowledge_fact"),FactPayload(Fact,Accessible));
        Payload->SetStringField(TEXT("belief_id"),BeliefId.ToString()); Payload->SetStringField(TEXT("selected_claim_id"),Selected.ToString());
        if (Chosen) Payload->SetStringField(TEXT("root_source_event_id"),Chosen->State->GetStringField(TEXT("root_source_event_id")));
        Payload->SetNumberField(TEXT("distinct_received_meanings"),Meanings.Num()); Payload->SetObjectField(TEXT("policy"),Policy);
        Payload->SetArrayField(TEXT("evidence_claims"),Index->GetArrayField(TEXT("claims")));
        if (!Emit(Store,Fact.SourceEventId,TEXT("knowledge.belief_resolved"),Owner,Subject,Tick,Payload,Error) ||
            !Store.UpsertKnowledgeFact(Fact,Error)) return false;
        Integer(Index,TEXT("sequence"),Sequence+1); Index->SetStringField(TEXT("selected_claim_id"),Selected.ToString());
    }
    Integer(Index,TEXT("next_due_tick"),Next); Integer(Index,TEXT("updated_tick"),Tick);
    return Store.UpsertEntity(BeliefId,TEXT("knowledge_belief"),Tick,Json(Index),Error) && Tx.Commit();
}

#include "OGCurrentTurnObservation.inl"

bool FOGCharacterWorldStateService::ObserveKnowledge(const FOGEntityId& Observer,const FOGContentId& DefinitionId,
    const FOGEntityId& SourceId,int64 Tick,bool& Changed,FString& Error,FOGOptionalPackageHost* Host)
{
    Changed=false; Transaction Tx(Store,Error); if (!Tx || !Exists(Store,Observer,Error)) return false;
    auto* D=Definition<UOGKnowledgeObservationDefinition>(DefinitionId,Error); FOGWorldEvent Event;
    if (!D || !Source(Store,SourceId,Tick,Event,Error)) return false;
    // A generic source path is not a substitute for the live observation
    // grant. In particular it may never turn a combat journal into a model.
    if (!D->CompleteTurnPerceptionCapability.IsNone() || !D->SourceEventTypes.Contains(Event.EventType)) return Tx.Commit();
    TSharedPtr<FJsonObject> Original,SourceValue;
    if (!Parse(Event.PayloadJson,Original,Error)) return false;
    if (!OGIndividualObservation::Project(Event,Observer,Original,SourceValue)) return Tx.Commit();
    const auto PerceivedSource=OGIndividualObservation::PerceivedSource(Event,SourceValue);
    FOGEntityId Subject=PerceivedSource;
    if (!D->SubjectField.IsEmpty())
    {
        const auto V=Path(SourceValue,D->SubjectField); FGuid G;
        if (!V || V->Type!=EJson::String || !FGuid::Parse(V->AsString(),G)) return Tx.Commit();
        Subject=FOGEntityId(G);
    }
    if (Subject.IsValid() && !Exists(Store,Subject,Error)) return false;
    if (D->bRequireDirectWitness && Event.PrimaryEntity!=Observer && !Event.RelatedEntities.Contains(Observer)) return Tx.Commit();
    if (!D->WitnessEntityPath.IsEmpty())
    {
        const auto Witnesses=Path(SourceValue,D->WitnessEntityPath);
        auto Matches=[&](const TSharedPtr<FJsonValue>& Value)
        {
            FString Text;
            if (Value && Value->TryGetString(Text)) return Text==Observer.ToString();
            return Value && Value->Type==EJson::Object && Id(Value->AsObject(),TEXT("entity_id"))==Observer;
        };
        bool Witnessed=Matches(Witnesses);
        if (Witnesses && Witnesses->Type==EJson::Array)
            for (const auto& Witness:Witnesses->AsArray()) Witnessed|=Matches(Witness);
        if (!Witnessed) return Tx.Commit();
    }
    auto Facts=MakeShared<FJsonObject>(); Facts->SetObjectField(TEXT("source_event"),SourceValue);
    Facts->SetStringField(TEXT("event_type"),Event.EventType.ToString());
    FOGStrategicRuleContext C; if (!Context(Store,Observer,Subject,Tick,Facts,C,Error)) return false; C.PackageHost=Host;
    C.Bindings.Add(TEXT("source"),PerceivedSource); C.Bindings.Add(TEXT("receipt"),SourceId);
    bool Perceived=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,D->PerceptionEligibilityJson,C,Perceived,Error)) return false;
    if (!Perceived) return Tx.Commit();
    TSharedPtr<FJsonObject> Value,PolicyState;
    if (D->bUseAuthoredPerception)
    {
        FOGContentId Descriptor; FString SourceSystem;
        if (!Parse(D->PerceivedValueJson,Value,Error) || !SemanticObservation(*D,Value,Descriptor,SourceSystem,Error)) return false;
        if (Descriptor.IsValid())
        {
            const auto Observed=Path(SourceValue,D->SourceValuePath); FString ObservedId;
            if (!Observed || Observed->Type!=EJson::String || !Observed->TryGetString(ObservedId)) return Tx.Commit();
            if (!FOGIntelligenceContentAdmissionService(Store,Host).DiscoverObserved(
                    Descriptor,SourceSystem,ObservedId,D->FactKey,SourceId,Tick,Value,Error)) return false;
            if (!Value) return Tx.Commit();
        }
    }
    else
    {
        const auto V=Path(SourceValue,D->SourceValuePath); if (!V) return Tx.Commit();
        if (V->Type==EJson::Object) Value=V->AsObject();
        else { Value=MakeShared<FJsonObject>(); Value->SetField(TEXT("value"),V); }
    }
    if (!Policy(Store,D->BeliefPolicyId,Host,PolicyState,Error)) return false;
    FOGEntityId Root=Id(SourceValue,TEXT("root_source_event_id")); if (!Root.IsValid()) Root=SourceId;
    FOGWorldEvent RootReceipt; if (!Source(Store,Root,Tick,RootReceipt,Error)) return false;
    if (!AddClaim(Store,Observer,Subject,D->FactKey,PerceivedSource,SourceId,Root,DefinitionId,Value,
        D->BeliefState,D->ConfidenceBps,D->EvidencePriority,D->CurrentEvidenceWorldTicks,PolicyState,
        D->MemoryTypeId,D->MemorySalienceBps,FOGContentId(),Tick,Changed,Error)) return false;
    return Tx.Commit();
}

bool FOGCharacterWorldStateService::BeginKnowledgeProfile(const FOGEntityId& Owner,const FOGContentId& DefinitionId,
    int64 Tick,FOGEntityId& OutRuntime,FString& Error,FOGOptionalPackageHost* Host)
{
    OutRuntime={}; Transaction Tx(Store,Error);
    auto* D=Definition<UOGKnowledgeProfileDefinition>(DefinitionId,Error);
    if (!Tx || !D || Tick<0 || !Exists(Store,Owner,Error)) return false;
    OutRuntime=Stable(TEXT("knowledge_profile:")+Owner.ToString()+TEXT(":")+DefinitionId.ToString());
    bool Found=false; TSharedPtr<FJsonObject> State;
    if (!Read(Store,OutRuntime,TEXT("knowledge_runtime"),Found,State,Error)) return false;
    if (Found) return ProfileMatches(Store,OutRuntime,State,Tick,Host,Error) && Tx.Commit();
    if (D->ReviewWorldTicks>MAX_int64-Tick) { Error=TEXT("Knowledge review exceeds canonical time."); return false; }
    State=MakeShared<FJsonObject>(); State->SetStringField(TEXT("owner_id"),Owner.ToString());
    State->SetStringField(TEXT("definition_id"),DefinitionId.ToString());
    State->SetStringField(TEXT("status"),TEXT("active")); Integer(State,TEXT("created_tick"),Tick);
    Integer(State,TEXT("review_interval"),D->ReviewWorldTicks);
    Integer(State,TEXT("next_due_tick"),D->ReviewWorldTicks>0?Tick+D->ReviewWorldTicks:-1);
    Integer(State,TEXT("sequence"),0);
    TArray<TSharedPtr<FJsonValue>> Observations,Consolidation;
    for (const auto& Rule:D->ObservationRules) Observations.Add(MakeShared<FJsonValueString>(Rule.ToString()));
    for (const auto& Rule:D->ConsolidationRules) Consolidation.Add(MakeShared<FJsonValueString>(Rule.ToString()));
    State->SetArrayField(TEXT("observation_rules"),Observations); State->SetArrayField(TEXT("consolidation_rules"),Consolidation);
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*D,Host,Provenance,Error)) return false;
    State->SetObjectField(TEXT("provenance"),Provenance);
    if (!Store.UpsertEntity(OutRuntime,TEXT("knowledge_runtime"),Tick,Json(State),Error) ||
        !Emit(Store,Stable(TEXT("knowledge_profile_started:")+OutRuntime.ToString()),TEXT("knowledge.profile_started"),
            Owner,OutRuntime,Tick,State,Error)) return false;
    return Tx.Commit();
}

bool FOGCharacterWorldStateService::WatchesKnowledgeEventType(FName EventType,bool& Watches,FString& Error) const
{
    Watches=false; FProfileSubscriptions Subscriptions(EventType);
    if (EventType!=TEXT("knowledge.reviewed") && !VisitKnowledgeRows(Store,TEXT("knowledge_runtime"),[&](const FOGEntityId& Runtime,bool& More)
    {
        bool Found=false; TSharedPtr<FJsonObject> State;
        if (!Read(Store,Runtime,TEXT("knowledge_runtime"),Found,State,Error)) return false;
        if (!Found || State->GetStringField(TEXT("status"))!=TEXT("active")) return true;
        TArray<FOGContentId> Perceptions; bool DirectReview=false;
        if (!Subscriptions.ReadRules(State,Perceptions,DirectReview,Error)) return false;
        Watches=!Perceptions.IsEmpty() || DirectReview; More=!Watches;
        return true;
    },Error)) return false;
    if (Watches) return true;
    return VisitKnowledgeRows(Store,TEXT("knowledge_transmission"),[&](const FOGEntityId& Transmission,bool& More)
    {
        bool Found=false; TSharedPtr<FJsonObject> State;
        if (!Read(Store,Transmission,TEXT("knowledge_transmission"),Found,State,Error)) return false;
        if (!Found) return true;
        const FString Status=State->GetStringField(TEXT("status"));
        if (Status!=TEXT("awaiting_delivery") && Status!=TEXT("in_transit")) return true;
        if (State->GetStringField(TEXT("delivery_receipt_type"))==EventType.ToString()) { Watches=true; More=false; return true; }
        const TArray<TSharedPtr<FJsonValue>>* Failures=nullptr;
        if (State->TryGetArrayField(TEXT("interruption_event_types"),Failures))
            for (const auto& Failure:*Failures) if (Failure->AsString()==EventType.ToString()) { Watches=true; More=false; return true; }
        return true;
    },Error);
}

bool FOGCharacterWorldStateService::ObserveKnowledgeEvent(const FOGEntityId& SourceId,int64 Tick,FString& Error,
    FOGOptionalPackageHost* Host)
{
    Transaction Tx(Store,Error); FOGWorldEvent Event;
    if (!Tx || !Source(Store,SourceId,Tick,Event,Error)) return false;
    FProfileSubscriptions Subscriptions(Event.EventType); TSharedPtr<FJsonObject> Raw;
    // A scheduled review is bookkeeping, not a new perception able to
    // recursively trigger itself. Its authorized periodic rules run at due.
    if (Event.EventType!=TEXT("knowledge.reviewed") && !VisitKnowledgeRows(Store,TEXT("knowledge_runtime"),[&](const FOGEntityId& Runtime,bool&)
    {
        bool Found=false; TSharedPtr<FJsonObject> State; int64 Created=0;
        if (!Read(Store,Runtime,TEXT("knowledge_runtime"),Found,State,Error)) return false;
        if (!Found || State->GetStringField(TEXT("status"))!=TEXT("active")) return true;
        if (!Integer(State,TEXT("created_tick"),Created,Error)) return false;
        if (Event.WorldTick<Created) return true;
        TArray<FOGContentId> Perceptions; bool DirectReview=false;
        if (!Subscriptions.ReadRules(State,Perceptions,DirectReview,Error)) return false;
        const auto Owner=Id(State,TEXT("owner_id"));
        bool NewEvidence=DirectReview && (Event.PrimaryEntity==Owner || Event.RelatedEntities.Contains(Owner));
        if (Perceptions.IsEmpty() && !NewEvidence) return true;
        TSharedPtr<FJsonObject> Visible;
        if (!Raw && !Parse(Event.PayloadJson,Raw,Error)) return false;
        if (!OGIndividualObservation::Project(Event,Owner,Raw,Visible)) return true;
        if (!ProfileMatches(Store,Runtime,State,Tick,Host,Error)) return false;
        for (const auto& Rule:Perceptions)
        {
            bool Changed=false;
            if (!ObserveKnowledge(Owner,Rule,SourceId,Tick,Changed,Error,Host)) return false;
            NewEvidence|=Changed;
        }
        if (NewEvidence && !State->GetArrayField(TEXT("consolidation_rules")).IsEmpty())
            return FReviewCauses(Store,Runtime,State,Tick,Error).Append(SourceId);
        return true;
    },Error)) return false;
    if (!VisitKnowledgeRows(Store,TEXT("knowledge_transmission"),[&](const FOGEntityId& Transmission,bool&)
    {
        bool Found=false; TSharedPtr<FJsonObject> State; int64 Sent=0,Due=0,Sequence=0;
        if (!Read(Store,Transmission,TEXT("knowledge_transmission"),Found,State,Error)) return false;
        if (!Found) return true;
        const FString Status=State->GetStringField(TEXT("status"));
        if (Status!=TEXT("awaiting_delivery") && Status!=TEXT("in_transit")) return true;
        if (!Integer(State,TEXT("created_tick"),Sent,Error) || !Integer(State,TEXT("earliest_delivery_tick"),Due,Error) ||
            !Integer(State,TEXT("sequence"),Sequence,Error)) return false;
        const auto Carrier=Id(State,TEXT("carrier_id"));
        const bool Carries=Event.PrimaryEntity==Transmission || Event.RelatedEntities.Contains(Transmission) ||
            (Carrier.IsValid() && (Event.PrimaryEntity==Carrier || Event.RelatedEntities.Contains(Carrier)));
        const auto Recipient=Id(State,TEXT("recipient_id"));
        const auto Sender=Id(State,TEXT("owner_id"));
        bool FailureKind=false; const TArray<TSharedPtr<FJsonValue>>* Failures=nullptr;
        if (State->TryGetArrayField(TEXT("interruption_event_types"),Failures))
            for (const auto& Failure:*Failures) FailureKind|=Failure->AsString()==Event.EventType.ToString();
        if (FailureKind && Event.WorldTick>=Sent && (Carries || Event.PrimaryEntity==Recipient ||
            Event.RelatedEntities.Contains(Recipient) || Event.PrimaryEntity==Sender || Event.RelatedEntities.Contains(Sender)))
        {
            TSharedPtr<FJsonObject> SourceState; if (!Parse(Event.PayloadJson,SourceState,Error)) return false;
            auto Facts=MakeShared<FJsonObject>(); Facts->SetObjectField(TEXT("message"),State); Facts->SetObjectField(TEXT("source_event"),SourceState);
            FOGStrategicRuleContext C; if (!Context(Store,Sender,Id(State,TEXT("subject_id")),Tick,Facts,C,Error)) return false;
            C.TargetId=Recipient; C.PackageHost=Host;
            C.Bindings.Add(TEXT("carrier"),Carrier); C.Bindings.Add(TEXT("recipient"),Recipient); C.Bindings.Add(TEXT("receipt"),SourceId);
            bool Interrupted=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,State->GetStringField(TEXT("interruption_predicate")),C,Interrupted,Error)) return false;
            if (Interrupted)
            {
                if (Sequence<0 || Sequence==MAX_int64) { Error=TEXT("Knowledge transmission sequence exhausted."); return false; }
                State->SetStringField(TEXT("status"),TEXT("interrupted")); State->SetStringField(TEXT("interruption_receipt_id"),SourceId.ToString());
                State->SetStringField(TEXT("transmission_id"),Transmission.ToString());
                Integer(State,TEXT("next_due_tick"),-1); Integer(State,TEXT("sequence"),Sequence+1); Integer(State,TEXT("updated_tick"),Tick);
                if (!Store.UpsertEntity(Transmission,TEXT("knowledge_transmission"),Tick,Json(State),Error) ||
                    !Emit(Store,Stable(TEXT("knowledge_interrupted:")+Transmission.ToString()),TEXT("knowledge.communication_interrupted"),
                        Sender,Recipient,Tick,ChannelNotice(State,Transmission),Error)) return false;
                return true;
            }
        }
        if (Status!=TEXT("awaiting_delivery") || State->GetStringField(TEXT("delivery_receipt_type"))!=Event.EventType.ToString()) return true;
        if (!Carries || Event.WorldTick<Sent || (Event.PrimaryEntity!=Recipient && !Event.RelatedEntities.Contains(Recipient))) return true;
        TSharedPtr<FJsonObject> Proof; if (!Parse(Event.PayloadJson,Proof,Error)) return false;
        if (!DeliveryMatches(Event,Proof,Transmission,State,Sent)) return true;
        if (Sequence<0 || Sequence==MAX_int64) { Error=TEXT("Knowledge transmission sequence exhausted."); return false; }
        State->SetStringField(TEXT("delivery_receipt_id"),SourceId.ToString());
        Integer(State,TEXT("actual_delivery_tick"),Event.WorldTick);
        State->SetStringField(TEXT("status"),TEXT("in_transit")); Integer(State,TEXT("next_due_tick"),FMath::Max(Tick,Due));
        Integer(State,TEXT("sequence"),Sequence+1);
        if (!Store.UpsertEntity(Transmission,TEXT("knowledge_transmission"),Tick,Json(State),Error)) return false;
        return true;
    },Error)) return false;
    return Tx.Commit();
}

bool FOGCharacterWorldStateService::CommunicateKnowledge(const FOGKnowledgeCommunicationRequest& R,int64 Tick,
    FOGEntityId& OutTransmission,int64& Next,FString& Error,FOGOptionalPackageHost* Host)
{
    OutTransmission={}; Next=-1; Transaction Tx(Store,Error);
    auto* D=Definition<UOGKnowledgeCommunicationDefinition>(R.DefinitionId,Error);
    if (!Tx || !D || Tick<0 || !R.RequestId.IsValid() || R.FactKey.IsNone() ||
        !Exists(Store,R.SenderId,Error) || !Exists(Store,R.RecipientId,Error) ||
        (R.SubjectId.IsValid() && !Exists(Store,R.SubjectId,Error))) return false;
    const FString Fingerprint=Hash(R.SenderId.ToString()+TEXT(":")+R.RecipientId.ToString()+TEXT(":")+R.SubjectId.ToString()+
        TEXT(":")+R.FactKey.ToString()+TEXT(":")+R.DefinitionId.ToString()+TEXT(":")+R.InterpreterId.ToString()+
        TEXT(":")+R.CarrierEntityId.ToString()+TEXT(":")+R.DeliveryReceiptId.ToString());
    OutTransmission=Stable(TEXT("knowledge_transmission:")+R.RequestId.ToString());
    bool Found=false; TSharedPtr<FJsonObject> State;
    if (!Read(Store,OutTransmission,TEXT("knowledge_transmission"),Found,State,Error)) return false;
    if (Found)
    {
        if (State->GetStringField(TEXT("request_fingerprint"))!=Fingerprint)
        { Error=TEXT("Communication request identity already belongs to a different actual message."); return false; }
        return Integer(State,TEXT("next_due_tick"),Next,Error) && Tx.Commit();
    }
    FOGKnowledgeFactRecord Fact; bool Visible=false;
    const bool Grounded=OGNarrativeBelief::Statement(R.FactKey) || R.FactKey==TEXT("combat.model");
    if (!Store.TryReadKnowledgeFact(R.SenderId,R.FactKey,R.SubjectId,Found,Fact,Error) || !Found ||
        Fact.OwnerEntityId!=R.SenderId || Fact.FactKey!=R.FactKey || Fact.SubjectEntityId!=R.SubjectId ||
        !(Grounded?OGGroundedKnowledge::Verify(Store,Fact,Tick,Visible,Error):
            FOGSharedWorldStateService(Store).VerifyKnowledgeEvidence(Fact,Tick,Visible,Error)) || !Visible)
    { if (Error.IsEmpty()) Error=TEXT("The speaker cannot communicate a belief they do not actually possess."); return false; }
    auto Facts=MakeShared<FJsonObject>(); Facts->SetObjectField(TEXT("sender_belief"),FactPayload(Fact,true));
    FOGStrategicRuleContext C; if (!Context(Store,R.SenderId,R.SubjectId,Tick,Facts,C,Error)) return false;
    C.TargetId=R.RecipientId; C.PackageHost=Host;
    C.Bindings.Add(TEXT("recipient"),R.RecipientId); C.Bindings.Add(TEXT("interpreter"),R.InterpreterId);
    C.Bindings.Add(TEXT("carrier"),R.CarrierEntityId);
    bool Allowed=false,CoLocated=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,D->EligibilityJson,C,Allowed,Error) ||
        !SameLocation(Store,R.SenderId,R.RecipientId,Tick,CoLocated,Error)) return false;
    if (!Allowed || (D->bRequireSameLocation && !CoLocated))
    { Error=TEXT("The actual participants and communication channel do not satisfy the authored conditions."); return false; }
    if ((R.CarrierEntityId.IsValid() && !Exists(Store,R.CarrierEntityId,Error)) ||
        (R.InterpreterId.IsValid() && !Exists(Store,R.InterpreterId,Error))) return false;
    if (D->DeliveryWorldTicks>MAX_int64-Tick || D->CurrentEvidenceWorldTicks>MAX_int64-Tick ||
        D->DeliveryDeadlineWorldTicks>MAX_int64-Tick)
    { Error=TEXT("Communication exceeds canonical time."); return false; }
    State=MakeShared<FJsonObject>(); State->SetStringField(TEXT("request_fingerprint"),Fingerprint);
    State->SetStringField(TEXT("owner_id"),R.SenderId.ToString()); State->SetStringField(TEXT("recipient_id"),R.RecipientId.ToString());
    State->SetStringField(TEXT("subject_id"),R.SubjectId.ToString()); State->SetStringField(TEXT("fact_key"),R.FactKey.ToString());
    State->SetStringField(TEXT("definition_id"),R.DefinitionId.ToString()); State->SetStringField(TEXT("channel"),D->Channel.ToString());
    State->SetStringField(TEXT("interpreter_id"),R.InterpreterId.ToString()); State->SetStringField(TEXT("carrier_id"),R.CarrierEntityId.ToString());
    State->SetStringField(TEXT("delivery_receipt_type"),D->RequiredDeliveryReceiptType.ToString());
    State->SetStringField(TEXT("delivery_receipt_id"),R.DeliveryReceiptId.ToString());
    State->SetStringField(TEXT("delivery_predicate"),D->DeliveryEligibilityJson);
    State->SetStringField(TEXT("interruption_predicate"),D->InterruptionEligibilityJson);
    TArray<TSharedPtr<FJsonValue>> Failures;
    for (const auto& Type:D->InterruptionEventTypes) Failures.Add(MakeShared<FJsonValueString>(Type.ToString()));
    State->SetArrayField(TEXT("interruption_event_types"),Failures);
    Integer(State,TEXT("delivery_deadline_tick"),D->DeliveryDeadlineWorldTicks>0?Tick+D->DeliveryDeadlineWorldTicks:-1);
    State->SetBoolField(TEXT("same_location"),D->bRequireSameLocation);
    State->SetBoolField(TEXT("requires_language"),D->bRequiresLanguage); State->SetBoolField(TEXT("written"),D->bWritten);
    State->SetStringField(TEXT("source_language"),D->SourceLanguageId.ToString()); State->SetStringField(TEXT("recipient_language"),D->RecipientLanguageId.ToString());
    State->SetNumberField(TEXT("speaker_proficiency"),D->MinimumSpeakerProficiencyBps);
    State->SetNumberField(TEXT("recipient_proficiency"),D->MinimumRecipientProficiencyBps);
    State->SetStringField(TEXT("translation_predicate"),D->TranslationEligibilityJson);
    State->SetStringField(TEXT("received_belief"),D->ReceivedBeliefState.ToString());
    State->SetNumberField(TEXT("received_confidence"),D->ReceivedConfidenceBps); State->SetNumberField(TEXT("priority"),D->EvidencePriority);
    State->SetStringField(TEXT("memory_type"),D->MemoryTypeId.ToString()); State->SetNumberField(TEXT("memory_salience"),D->MemorySalienceBps);
    Integer(State,TEXT("evidence_lifetime"),D->CurrentEvidenceWorldTicks); Integer(State,TEXT("created_tick"),Tick);
    Integer(State,TEXT("sequence"),0); Integer(State,TEXT("earliest_delivery_tick"),Tick+D->DeliveryWorldTicks);
    TSharedPtr<FJsonObject> Value,PolicyState,Provenance;
    if (!Parse(D->bAuthorDistortedAssertion?D->DistortedAssertionJson:Fact.ValueJson,Value,Error) ||
        !Policy(Store,D->RecipientBeliefPolicyId,Host,PolicyState,Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*D,Host,Provenance,Error)) return false;
    // A communication can carry the speaker's interpretation of witnessed
    // mechanics. It cannot confer their private complete observation or
    // present a serialized native checkpoint as another actor's perception.
    OGNarrativeBelief::HideEditorialStatus(R.FactKey,Value);
    if (R.FactKey==TEXT("combat.model"))
    {
        Value->RemoveField(TEXT("checkpoint_base64"));
        Value->SetStringField(TEXT("schema"),TEXT("noworld.reported-combat-mechanics.v1"));
    }
    State->SetObjectField(TEXT("assertion"),Value); State->SetObjectField(TEXT("belief_policy"),PolicyState);
    State->SetObjectField(TEXT("sender_belief"),FactPayload(Fact,true)); State->SetObjectField(TEXT("provenance"),Provenance);
    FOGEntityId Root=Fact.SourceEventId; FOGWorldEvent FactReceipt;
    if (Fact.SourceEventId.IsValid())
    {
        if (!Source(Store,Fact.SourceEventId,Tick,FactReceipt,Error)) return false;
        TSharedPtr<FJsonObject> Proof; if (!Parse(FactReceipt.PayloadJson,Proof,Error)) return false;
        const auto Earlier=Id(Proof,TEXT("root_source_event_id")); if (Earlier.IsValid()) Root=Earlier;
    }
    const auto SentReceipt=Stable(TEXT("knowledge_sent:")+OutTransmission.ToString());
    if (!Root.IsValid() || D->bAuthorDistortedAssertion) Root=SentReceipt;
    State->SetStringField(TEXT("root_source_event_id"),Root.ToString());
    bool Understood=false;
    if (!Comprehension(Store,State,C,Understood,Error)) return false;
    State->SetBoolField(TEXT("understood_at_send"),Understood);
    bool Encoded=!D->bRequiresLanguage,Translated=false;
    if (D->bRequiresLanguage &&
        (!Proficiency(Store,R.SenderId,D->SourceLanguageId,D->bWritten,D->MinimumSpeakerProficiencyBps,Tick,Encoded,Error) ||
         !FOGStrategicRuleExecution::Evaluate(Store,D->TranslationEligibilityJson,C,Translated,Error))) return false;
    State->SetBoolField(TEXT("encoded_at_send"),Encoded || Translated);
    State->SetBoolField(TEXT("message_materialized"),true);
    TMap<FOGContentId,int64> Costs;
    for (const auto& Cost:D->Costs)
    {
        int64& Total=Costs.FindOrAdd(Cost.ResourceId);
        if (Cost.Amount>MAX_int64-Total) { Error=TEXT("Communication resource cost overflow."); return false; }
        Total+=Cost.Amount;
    }
    for (const auto& Cost:Costs)
    {
        int64 Stock=0; if (!Store.TryReadResourceBalance(R.SenderId,Cost.Key,Found,Stock,Error,Tick)) return false;
        if (!Found || Stock<Cost.Value) { Error=TEXT("The actual communication mechanism lacks its required resources."); return false; }
        if (!Store.SetResourceBalance(R.SenderId,Cost.Key,Stock-Cost.Value,Error,Tick)) return false;
    }
    if (R.DeliveryReceiptId.IsValid())
    {
        FOGWorldEvent Delivery; if (!Source(Store,R.DeliveryReceiptId,Tick,Delivery,Error)) return false;
        TSharedPtr<FJsonObject> Proof;
        if (!Parse(Delivery.PayloadJson,Proof,Error)) return false;
        if (!DeliveryMatches(Delivery,Proof,OutTransmission,State,Tick))
        { Error=TEXT("Communication delivery proof does not bind the actual channel and recipient."); return false; }
        Integer(State,TEXT("actual_delivery_tick"),Delivery.WorldTick);
    }
    const bool Waiting=!D->RequiredDeliveryReceiptType.IsNone() && !R.DeliveryReceiptId.IsValid();
    State->SetStringField(TEXT("status"),Waiting?TEXT("awaiting_delivery"):TEXT("in_transit"));
    Next=Waiting?(D->DeliveryDeadlineWorldTicks>0?Tick+D->DeliveryDeadlineWorldTicks:-1):Tick+D->DeliveryWorldTicks;
    if (!Waiting && D->DeliveryDeadlineWorldTicks>0) Next=FMath::Min(Next,Tick+D->DeliveryDeadlineWorldTicks);
    Integer(State,TEXT("next_due_tick"),Next);
    if (!Store.UpsertEntity(OutTransmission,TEXT("knowledge_transmission"),Tick,Json(State),Error) ||
        !Emit(Store,SentReceipt,TEXT("knowledge.communication_started"),R.SenderId,R.RecipientId,Tick,
            ChannelNotice(State,OutTransmission),Error)) return false;
    return Tx.Commit();
}

bool FOGCharacterWorldStateService::AdvanceKnowledgeTransmission(const FOGEntityId& Transmission,int64 Tick,
    int64& Next,FString& Outcome,FString& Error)
{
    Next=-1; Outcome=TEXT("{\"effects_applied\":false}"); Transaction Tx(Store,Error);
    bool Found=false; TSharedPtr<FJsonObject> State; int64 Due=0,Sequence=0;
    if (!Tx || !Read(Store,Transmission,TEXT("knowledge_transmission"),Found,State,Error) || !Found ||
        !Integer(State,TEXT("next_due_tick"),Due,Error) || !Integer(State,TEXT("sequence"),Sequence,Error)) return false;
    const FString Status=State->GetStringField(TEXT("status"));
    if ((Status!=TEXT("in_transit") && Status!=TEXT("awaiting_delivery")) || Due<0) return Tx.Commit();
    if (Tick<Due) { Next=Due; return Tx.Commit(); }
    const auto Sender=Id(State,TEXT("owner_id")),Recipient=Id(State,TEXT("recipient_id")),Subject=Id(State,TEXT("subject_id"));
    int64 Deadline=-1,Earliest=0;
    if (!Integer(State,TEXT("delivery_deadline_tick"),Deadline,Error) || !Integer(State,TEXT("earliest_delivery_tick"),Earliest,Error)) return false;
    int64 ActualDelivery=Earliest;
    if (State->HasField(TEXT("actual_delivery_tick")) && !Integer(State,TEXT("actual_delivery_tick"),ActualDelivery,Error)) return false;
    const bool MissedDeadline=Deadline>=0 && Tick>=Deadline &&
        (Status==TEXT("awaiting_delivery") || Earliest>Deadline || ActualDelivery>Deadline);
    auto Facts=MakeShared<FJsonObject>(); Facts->SetObjectField(TEXT("message"),State);
    FOGStrategicRuleContext C; if (!Context(Store,Sender,Subject,Tick,Facts,C,Error)) return false; C.TargetId=Recipient;
    C.Bindings.Add(TEXT("recipient"),Recipient); C.Bindings.Add(TEXT("carrier"),Id(State,TEXT("carrier_id")));
    C.Bindings.Add(TEXT("interpreter"),Id(State,TEXT("interpreter_id"))); C.Bindings.Add(TEXT("transmission"),Transmission);
    const auto DeliveryId=Id(State,TEXT("delivery_receipt_id"));
    if (DeliveryId.IsValid())
    {
        FOGWorldEvent Delivery; TSharedPtr<FJsonObject> Proof;
        int64 Sent=0;
        if (!Source(Store,DeliveryId,Tick,Delivery,Error) || !Parse(Delivery.PayloadJson,Proof,Error) ||
            !Integer(State,TEXT("created_tick"),Sent,Error)) return false;
        if (Delivery.WorldTick!=ActualDelivery || !DeliveryMatches(Delivery,Proof,Transmission,State,Sent))
        { Error=TEXT("Retained delivery no longer matches this exact transmission."); return false; }
        Facts->SetObjectField(TEXT("delivery"),Proof); C.Bindings.Add(TEXT("delivery_receipt"),DeliveryId);
    }
    else if (Status==TEXT("in_transit") && !FName(*State->GetStringField(TEXT("delivery_receipt_type"))).IsNone())
    { Error=TEXT("An in-transit message lost its required delivery proof."); return false; }
    bool Eligible=false,CoLocated=false,Understood=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,State->GetStringField(TEXT("delivery_predicate")),C,Eligible,Error) ||
        !SameLocation(Store,Sender,Recipient,Tick,CoLocated,Error) || !Comprehension(Store,State,C,Understood,Error)) return false;
    const bool Delivered=!MissedDeadline && Status==TEXT("in_transit") && Tick>=Earliest &&
        Eligible && (!State->GetBoolField(TEXT("same_location")) || CoLocated);
    const bool Received=Delivered && Understood;
    auto Receipt=MakeShared<FJsonObject>(); Receipt->SetStringField(TEXT("transmission_id"),Transmission.ToString());
    Receipt->SetStringField(TEXT("sender_id"),Sender.ToString()); Receipt->SetStringField(TEXT("recipient_id"),Recipient.ToString());
    Receipt->SetStringField(TEXT("channel"),State->GetStringField(TEXT("channel")));
    if (Received)
    {
        OGNarrativeBelief::HideEditorialStatus(FName(*State->GetStringField(TEXT("fact_key"))),State->GetObjectField(TEXT("assertion")));
        if (FName(*State->GetStringField(TEXT("fact_key")))==TEXT("combat.model"))
        {
            const auto Assertion=State->GetObjectField(TEXT("assertion"));
            Assertion->RemoveField(TEXT("checkpoint_base64"));
            Assertion->SetStringField(TEXT("schema"),TEXT("noworld.reported-combat-mechanics.v1"));
        }
        Receipt->SetStringField(TEXT("subject_id"),Subject.ToString()); Receipt->SetStringField(TEXT("fact_key"),State->GetStringField(TEXT("fact_key")));
        Receipt->SetStringField(TEXT("root_source_event_id"),State->GetStringField(TEXT("root_source_event_id")));
        Receipt->SetObjectField(TEXT("assertion"),State->GetObjectField(TEXT("assertion")));
        Receipt->SetObjectField(TEXT("provenance"),State->GetObjectField(TEXT("provenance")));
    }
    Receipt->SetStringField(TEXT("status"),Received?TEXT("received"):Delivered?TEXT("uncomprehended"):TEXT("interrupted"));
    Receipt->SetBoolField(TEXT("delivered"),Delivered); Receipt->SetBoolField(TEXT("understood"),Received);
    Receipt->SetBoolField(TEXT("deadline_missed"),MissedDeadline);
    Receipt->SetBoolField(TEXT("effects_applied"),Received); Integer(Receipt,TEXT("resolved_tick"),Tick);
    const auto ReceiptId=Stable(TEXT("knowledge_delivery:")+Transmission.ToString()+TEXT(":")+LexToString(Sequence));
    if (!Emit(Store,ReceiptId,Received?FName(TEXT("knowledge.communication_received")):
        Delivered?FName(TEXT("knowledge.communication_uncomprehended")):FName(TEXT("knowledge.communication_interrupted")),
        Recipient,Sender,Tick,Receipt,Error)) return false;
    if (Received)
    {
        int64 Lifetime=0; if (!Integer(State,TEXT("evidence_lifetime"),Lifetime,Error)) return false;
        bool Changed=false;
        // A report, even one repeated verbatim, is never the recipient's
        // own presentation witness. Keep both when the recipient was there.
        const FName OriginalKey(*State->GetStringField(TEXT("fact_key")));
        const FName ReceivedKey=OGNarrativeBelief::Presented(OriginalKey)?FName(TEXT("narrative.report")):
            OriginalKey==TEXT("combat.model")?FName(TEXT("combat.report")):OriginalKey;
        if (!AddClaim(Store,Recipient,Subject,ReceivedKey,Sender,ReceiptId,
            Id(State,TEXT("root_source_event_id")),FOGContentId(State->GetStringField(TEXT("definition_id"))),
            State->GetObjectField(TEXT("assertion")),FName(*State->GetStringField(TEXT("received_belief"))),
            static_cast<int32>(State->GetNumberField(TEXT("received_confidence"))),
            static_cast<int32>(State->GetNumberField(TEXT("priority"))),Lifetime,State->GetObjectField(TEXT("belief_policy")),
            FOGContentId(State->GetStringField(TEXT("memory_type"))),static_cast<int32>(State->GetNumberField(TEXT("memory_salience"))),
            FOGContentId(State->GetStringField(TEXT("recipient_language"))),Tick,Changed,Error)) return false;
        Receipt->SetBoolField(TEXT("belief_changed"),Changed);
    }
    State->SetStringField(TEXT("status"),Receipt->GetStringField(TEXT("status")));
    State->SetStringField(TEXT("resolved_receipt_id"),ReceiptId.ToString());
    Integer(State,TEXT("next_due_tick"),-1); Integer(State,TEXT("updated_tick"),Tick); Integer(State,TEXT("sequence"),Sequence+1);
    if (!Store.UpsertEntity(Transmission,TEXT("knowledge_transmission"),Tick,Json(State),Error)) return false;
    Outcome=Json(Receipt); return Tx.Commit();
}

bool FOGCharacterWorldStateService::VerifyKnowledgeReceipt(IOGWorldStore& Store,const FOGKnowledgeFactRecord& Fact,
    int64 Tick,bool& Visible,FString& Error)
{
    Visible=false;
    if (!Fact.SourceEventId.IsValid() || Fact.LearnedWorldTick<0 || Fact.UpdatedWorldTick>Tick ||
        Fact.LearnedWorldTick>Fact.UpdatedWorldTick || !Fact.bHasEvidenceWorldTick ||
        Fact.EvidenceWorldTick<0 || Fact.EvidenceWorldTick>Fact.UpdatedWorldTick) return true;
    bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(Fact.SourceEventId,Found,Event,Error)) return false;
    const bool Native=Event.EventType==TEXT("interaction.action_completed") || Event.EventType==TEXT("ecology.source_surveyed");
    if (!Found || (!Native && Event.EventType!=TEXT("knowledge.belief_resolved") && Event.EventType!=TEXT("knowledge.assertion_resolved")) ||
        (Event.PrimaryEntity!=Fact.OwnerEntityId && (!Native || !Event.RelatedEntities.Contains(Fact.OwnerEntityId))) ||
        (Fact.SubjectEntityId.IsValid() && !Event.RelatedEntities.Contains(Fact.SubjectEntityId)) ||
        Event.WorldTick!=Fact.UpdatedWorldTick) return true;
    TSharedPtr<FJsonObject> Payload; if (!Parse(Event.PayloadJson,Payload,Error)) return false;
    TArray<TSharedPtr<FJsonValue>> Rows;
    if (Native)
    { const TArray<TSharedPtr<FJsonValue>>* Proofs=nullptr; if (!Payload->TryGetArrayField(TEXT("knowledge_facts"),Proofs)) return true; Rows=*Proofs; }
    else
    { const TSharedPtr<FJsonObject>* Proof=nullptr; if (!Payload->TryGetObjectField(TEXT("knowledge_fact"),Proof)) return true; Rows.Add(MakeShared<FJsonValueObject>(*Proof)); }
    int32 Matches=0;
    for (const auto& Row:Rows)
    {
        if (!Row || Row->Type!=EJson::Object) return true;
        const auto Proof=Row->AsObject();
        if (Id(Proof,TEXT("owner_id"))!=Fact.OwnerEntityId || Id(Proof,TEXT("subject_id"))!=Fact.SubjectEntityId ||
            Proof->GetStringField(TEXT("fact_key"))!=Fact.FactKey.ToString()) continue;
        int64 Learned=0,Updated=0,Evidence=0; bool Accessible=false;
        if (!Integer(Proof,TEXT("learned_tick"),Learned,Error) || !Integer(Proof,TEXT("updated_tick"),Updated,Error) ||
            !Integer(Proof,TEXT("evidence_tick"),Evidence,Error)) return false;
        Proof->TryGetBoolField(TEXT("accessible"),Accessible);
        if (!Accessible || Id(Proof,TEXT("source_entity_id"))!=Fact.SourceEntityId ||
            Proof->GetStringField(TEXT("value_json"))!=Fact.ValueJson || Proof->GetStringField(TEXT("belief_state"))!=Fact.BeliefState.ToString() ||
            Proof->GetNumberField(TEXT("confidence_bps"))!=Fact.ConfidenceBps || Learned!=Fact.LearnedWorldTick ||
            Updated!=Fact.UpdatedWorldTick || Evidence!=Fact.EvidenceWorldTick ||
            Proof->GetStringField(TEXT("language_id"))!=Fact.LanguageContextId.ToString()) return true;
        ++Matches;
    }
    Visible=Matches==1;
    return true;
}

bool FOGCharacterWorldStateService::RecordSemanticMemory(const FOGSemanticMemoryRecord& Memory,
    int64 WorldTick,FString& OutError)
{
    // Direct native interaction consequences and knowledge claims share one
    // memory store. Only the knowledge/mechanic paths may create or replace
    // belief ownership, seals, revisions and consolidation lineage.
    Transaction Tx(Store,OutError);
    TSharedPtr<FJsonObject> State;
    if (!Tx || !Parse(Memory.StateJson.IsEmpty()?FString(TEXT("{}")):Memory.StateJson,State,OutError)) return false;
    for (const TCHAR* Field:{TEXT("claim_id"),TEXT("belief_id"),TEXT("semantic_sources"),TEXT("last_operation_receipt"),
        TEXT("consolidation_rule"),TEXT("consolidation_lineage"),TEXT("reviewed_inputs"),TEXT("semantic_subjects"),TEXT("access_before_seal")})
    {
        if (State->HasField(Field))
        { OutError=TEXT("A direct memory cannot replace an authored knowledge or access mechanism."); return false; }
    }
    FString Access;
    if (State->HasField(TEXT("access_state")) &&
        (!State->TryGetStringField(TEXT("access_state"),Access) || Access!=TEXT("accessible")))
    { OutError=TEXT("Memory access changes require the actual memory operation."); return false; }
    bool Found=false; FOGSemanticMemoryRecord Previous;
    if (!Store.TryReadSemanticMemory(Memory.MemoryId,Found,Previous,OutError)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> Old; if (!Parse(Previous.StateJson,Old,OutError)) return false;
        int64 Changed=0; FString Prior;
        if (Previous.OwnerEntityId!=Memory.OwnerEntityId || Previous.SubjectEntityId!=Memory.SubjectEntityId ||
            Previous.MemoryTypeId!=Memory.MemoryTypeId || Old->HasField(TEXT("claim_id")) || Old->HasField(TEXT("belief_id")) ||
            Old->HasField(TEXT("semantic_sources")) || Old->HasField(TEXT("last_operation_receipt")) ||
            (Old->HasField(TEXT("access_state")) && (!Old->TryGetStringField(TEXT("access_state"),Prior) || Prior!=TEXT("accessible"))) ||
            (Old->HasField(TEXT("updated_tick")) && (!Integer(Old,TEXT("updated_tick"),Changed,OutError) || Changed>WorldTick)))
        { OutError=TEXT("A direct memory cannot overwrite a protected or unrelated personal history."); return false; }
    }
    bool Witnessed=false;
    if (Memory.SourceEventId.IsValid())
    {
        FOGWorldEvent Event;
        if (!Source(Store,Memory.SourceEventId,WorldTick,Event,OutError)) return false;
        Witnessed=Event.PrimaryEntity==Memory.OwnerEntityId || Event.RelatedEntities.Contains(Memory.OwnerEntityId);
    }
    if (Witnessed)
    {
        if (!State->HasField(TEXT("semantic_value")))
        {
            // Preserve direct content keys for existing authored predicates,
            // while exposing exactly their meaning to the private consumer.
            auto Value=MakeShared<FJsonObject>(); Value->Values=State->Values;
            Value->RemoveField(TEXT("access_state")); Value->RemoveField(TEXT("updated_tick"));
            State->SetObjectField(TEXT("semantic_value"),Value);
        }
        else if (!State->HasTypedField<EJson::Object>(TEXT("semantic_value")))
        { OutError=TEXT("A direct semantic meaning must be a structured object."); return false; }
        State->SetStringField(TEXT("access_state"),TEXT("accessible"));
    }
    else if (State->HasField(TEXT("access_state")))
    { OutError=TEXT("An unwitnessed summary cannot grant private intelligence access."); return false; }
    Integer(State,TEXT("updated_tick"),WorldTick);
    auto Record=Memory; Record.StateJson=Json(State);
    return Store.UpsertSemanticMemory(Record,WorldTick,OutError) && Tx.Commit();
}

bool FOGCharacterWorldStateService::VisitAccessibleMemories(IOGWorldStore& Store,const FOGEntityId& Owner,int64 Tick,
    TFunctionRef<bool(const FOGSemanticMemoryRecord&,const TSharedPtr<FJsonObject>&,bool&)> Visit,FString& Error)
{
    if (!Owner.IsValid() || Tick<0)
    { Error=TEXT("Semantic memory requires an actual owner and observation boundary."); return false; }
    return Store.VisitSemanticMemoriesByOwner(Owner,[&](const FOGSemanticMemoryRecord& Row,bool& Continue)
    {
        if (Row.OwnerEntityId!=Owner || !Row.MemoryId.IsValid())
        { Error=TEXT("Semantic memory cannot cross the individual owner's history."); return false; }
        TSharedPtr<FJsonObject> State; if (!Parse(Row.StateJson,State,Error)) return false;
        // Unclassified legacy summaries retain their existing non-model behavior.
        // Explicit access classes are never relaxed or reinterpreted here.
        FString Access;
        if (State->HasField(TEXT("access_state")) &&
            (!State->TryGetStringField(TEXT("access_state"),Access) || Access!=TEXT("accessible"))) return true;
        int64 Changed=Tick;
        if (State->HasField(TEXT("updated_tick")) && !Integer(State,TEXT("updated_tick"),Changed,Error)) return false;
        if (Changed<0 || Changed>Tick) return true;
        if (Row.SourceEventId.IsValid())
        {
            bool Found=false; FOGWorldEvent Event;
            if (!Store.TryReadWorldEvent(Row.SourceEventId,Found,Event,Error)) return false;
            if (!Found || Event.WorldTick<0 || Event.WorldTick>Changed) return true;
        }
        return Visit(Row,State,Continue);
    },Error);
}

bool FOGCharacterWorldStateService::ReadAccessibleMemories(IOGWorldStore& Store,const FOGEntityId& Owner,
    int64 Tick,TArray<FOGSemanticMemoryRecord>& Out,FString& Error)
{
    Out.Reset();
    if (!VisitAccessibleMemories(Store,Owner,Tick,[&](const auto& Row,const auto&,bool&)
        { Out.Add(Row); return true; },Error))
    { Out.Reset(); return false; }
    return true;
}

bool FOGCharacterWorldStateService::ApplyMemoryOperation(const FOGEntityId& Owner,const TArray<FOGEntityId>& Memories,
    const FOGContentId& DefinitionId,const FOGEntityId& SourceId,const FOGEntityId& Request,int64 Tick,
    FOGEntityId& OutMemory,FString& Error,FOGOptionalPackageHost* Host)
{
    return ApplyMemoryOperationInternal(Owner,Memories,DefinitionId,SourceId,Request,Tick,OutMemory,Error,Host,{});
}

bool FOGCharacterWorldStateService::ApplyMemoryOperationInternal(const FOGEntityId& Owner,const TArray<FOGEntityId>& Memories,
    const FOGContentId& DefinitionId,const FOGEntityId& SourceId,const FOGEntityId& Request,int64 Tick,
    FOGEntityId& OutMemory,FString& Error,FOGOptionalPackageHost* Host,const FOGEntityId& ReviewId)
{
    OutMemory={}; Transaction Tx(Store,Error);
    auto* D=Definition<UOGSemanticMemoryOperationDefinition>(DefinitionId,Error); FOGWorldEvent Event;
    if (!Tx || !D || !Request.IsValid() || Memories.IsEmpty() || !Exists(Store,Owner,Error) ||
        !Source(Store,SourceId,Tick,Event,Error)) return false;
    if (!D->SourceEventTypes.IsEmpty() && !D->SourceEventTypes.Contains(Event.EventType))
    { Error=TEXT("This actual event cannot cause the authored memory operation."); return false; }
    if (ReviewId.IsValid() && D->Operation!=EOGMemoryOperation::Consolidate)
    { Error=TEXT("Automatic review cannot issue another memory mechanic."); return false; }
    const auto ReceiptId=Stable(TEXT("memory_operation:")+Request.ToString());
    bool Found=false; FOGWorldEvent Existing;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Existing,Error)) return false;
    TArray<FOGEntityId> Inputs=Memories; Inputs.Sort([](const FOGEntityId& A,const FOGEntityId& B){return A.ToString()<B.ToString();});
    FString Fingerprint=Owner.ToString()+TEXT(":")+DefinitionId.ToString()+TEXT(":")+SourceId.ToString();
    for (const auto& Input:Inputs) Fingerprint+=TEXT(":")+Input.ToString();
    if (ReviewId.IsValid()) Fingerprint+=TEXT(":review:")+ReviewId.ToString();
    Fingerprint=Hash(Fingerprint);
    if (Found)
    {
        TSharedPtr<FJsonObject> Previous; if (!Parse(Existing.PayloadJson,Previous,Error)) return false;
        FString PreviousFingerprint;
        if (Existing.EventType!=TEXT("memory.operation_resolved") || Existing.WorldTick>Tick || Existing.WorldTick<Event.WorldTick ||
            Existing.PrimaryEntity!=Owner || Id(Previous,TEXT("owner_id"))!=Owner || Id(Previous,TEXT("source_event_id"))!=SourceId ||
            Id(Previous,TEXT("review_id"))!=ReviewId || !Previous->TryGetStringField(TEXT("request_fingerprint"),PreviousFingerprint) ||
            PreviousFingerprint!=Fingerprint)
        { Error=TEXT("Memory operation request is already bound to another causal transition."); return false; }
        OutMemory=Id(Previous,TEXT("output_memory_id")); return Tx.Commit();
    }
    TArray<FOGSemanticMemoryRecord> Rows; TArray<TSharedPtr<FJsonValue>> InputStates;
    TSet<FOGEntityId> Seen; TSet<FOGEntityId> Beliefs; TSet<FString> Lineage,Subjects;
    if (D->Operation==EOGMemoryOperation::Consolidate) Lineage.Add(DefinitionId.ToString());
    for (const auto& Input:Inputs)
    {
        if (Seen.Contains(Input)) continue; Seen.Add(Input);
        FOGSemanticMemoryRecord Row; TSharedPtr<FJsonObject> State;
        if (!Store.TryReadSemanticMemory(Input,Found,Row,Error) || !Found || Row.OwnerEntityId!=Owner ||
            (!D->InputMemoryTypes.IsEmpty() && !D->InputMemoryTypes.Contains(Row.MemoryTypeId)) ||
            !Parse(Row.StateJson,State,Error))
        { if (Error.IsEmpty()) Error=TEXT("The memory mechanic does not own all required existing semantic memories."); return false; }
        if (Row.SourceEventId.IsValid()) { FOGWorldEvent MemorySource; if (!Source(Store,Row.SourceEventId,Tick,MemorySource,Error)) return false; }
        int64 PreviousTick=0;
        if (State->HasField(TEXT("updated_tick")) &&
            (!Integer(State,TEXT("updated_tick"),PreviousTick,Error) || PreviousTick<0 || PreviousTick>Tick))
        { Error=TEXT("A memory mechanic cannot precede a retained memory transition."); return false; }
        FString Access=TEXT("accessible");
        if (State->HasField(TEXT("access_state")) && !State->TryGetStringField(TEXT("access_state"),Access))
        { Error=TEXT("A memory has no valid retained access classification."); return false; }
        if (D->Operation==EOGMemoryOperation::Restore)
        {
            if (Access!=TEXT("sealed"))
            { Error=TEXT("Memory restoration requires an actual existing seal."); return false; }
        }
        else if (D->Operation!=EOGMemoryOperation::Destroy &&
            Access!=TEXT("accessible") && Access!=TEXT("consolidated"))
        { Error=TEXT("Sealed, revised and destroyed memories cannot be recycled through another memory operation."); return false; }
        if (D->Operation==EOGMemoryOperation::Consolidate && !MemoryLineage(State,Lineage,Error)) return false;
        if (Row.SubjectEntityId.IsValid()) Subjects.Add(Row.SubjectEntityId.ToString());
        const TArray<TSharedPtr<FJsonValue>>* PriorSubjects=nullptr;
        if (State->TryGetArrayField(TEXT("semantic_subjects"),PriorSubjects))
        {
            for (const auto& Item:*PriorSubjects)
            {
                FGuid G;
                if (!Item || Item->Type!=EJson::String || !FGuid::Parse(Item->AsString(),G) || !G.IsValid())
                { Error=TEXT("An input recollection has an invalid subject."); return false; }
                Subjects.Add(FOGEntityId(G).ToString());
            }
        }
        auto InputState=MakeShared<FJsonObject>(); InputState->SetStringField(TEXT("memory_id"),Input.ToString());
        if (Row.SubjectEntityId.IsValid()) InputState->SetStringField(TEXT("subject_id"),Row.SubjectEntityId.ToString());
        if (Row.SourceEventId.IsValid()) InputState->SetStringField(TEXT("source_event_id"),Row.SourceEventId.ToString());
        InputState->SetObjectField(TEXT("semantic_state"),State); InputStates.Add(MakeShared<FJsonValueObject>(InputState));
        const auto Belief=Id(State,TEXT("belief_id")); if (Belief.IsValid()) Beliefs.Add(Belief);
        Rows.Add(Row);
    }
    auto Facts=MakeShared<FJsonObject>(); Facts->SetArrayField(TEXT("memories"),InputStates);
    TSharedPtr<FJsonObject> SourceState; if (!Parse(Event.PayloadJson,SourceState,Error)) return false;
    if (ReviewId.IsValid())
    {
        TSharedPtr<FJsonObject> Visible;
        if (!OGIndividualObservation::Project(Event,Owner,SourceState,Visible)) return Tx.Commit();
        SourceState=Visible;
    }
    const auto PerceivedSource=ReviewId.IsValid()?OGIndividualObservation::PerceivedSource(Event,SourceState):Event.PrimaryEntity;
    Facts->SetObjectField(TEXT("source_event"),SourceState);
    FOGStrategicRuleContext C; if (!Context(Store,Owner,PerceivedSource,Tick,Facts,C,Error)) return false; C.PackageHost=Host;
    C.Bindings.Add(TEXT("receipt"),SourceId); C.Bindings.Add(TEXT("source"),PerceivedSource);
    bool Eligible=false; if (!FOGStrategicRuleExecution::Evaluate(Store,D->EligibilityJson,C,Eligible,Error)) return false;
    // A personal review is an opportunity, not a forced transition. Use
    // this same sorted input set and visibility for admission and execution.
    if (!Eligible && ReviewId.IsValid()) return Tx.Commit();
    if (!Eligible) { Error=TEXT("The real memory-changing circumstances do not satisfy the authored mechanism."); return false; }
    TSharedPtr<FJsonObject> Semantic,Provenance;
    if (!Parse(D->SemanticStateJson,Semantic,Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*D,Host,Provenance,Error)) return false;
    auto Receipt=MakeShared<FJsonObject>(); Receipt->SetStringField(TEXT("request_fingerprint"),Fingerprint);
    if (ReviewId.IsValid()) Receipt->SetStringField(TEXT("review_id"),ReviewId.ToString());
    WriteLineage(Receipt,Lineage);
    Receipt->SetStringField(TEXT("owner_id"),Owner.ToString()); Receipt->SetStringField(TEXT("source_event_id"),SourceId.ToString());
    Receipt->SetStringField(TEXT("definition_id"),DefinitionId.ToString()); Receipt->SetNumberField(TEXT("operation"),static_cast<uint8>(D->Operation));
    Receipt->SetArrayField(TEXT("input_memories"),InputStates); Receipt->SetObjectField(TEXT("semantic_result"),Semantic);
    Receipt->SetObjectField(TEXT("provenance"),Provenance); Integer(Receipt,TEXT("resolved_tick"),Tick);
    if (D->Operation==EOGMemoryOperation::Consolidate || D->Operation==EOGMemoryOperation::Revise)
        OutMemory=Stable(TEXT("memory_output:")+ReceiptId.ToString());
    Receipt->SetStringField(TEXT("output_memory_id"),OutMemory.ToString());
    if (!Emit(Store,ReceiptId,TEXT("memory.operation_resolved"),Owner,OutMemory,Tick,Receipt,Error)) return false;
    for (auto& Row:Rows)
    {
        TSharedPtr<FJsonObject> State; if (!Parse(Row.StateJson,State,Error)) return false;
        FString PreviousAccess=TEXT("accessible"); State->TryGetStringField(TEXT("access_state"),PreviousAccess);
        FString Restored=TEXT("accessible");
        if (D->Operation==EOGMemoryOperation::Seal)
            State->SetStringField(TEXT("access_before_seal"),PreviousAccess);
        else if (D->Operation==EOGMemoryOperation::Restore)
        {
            if (State->HasField(TEXT("access_before_seal")) &&
                (!State->TryGetStringField(TEXT("access_before_seal"),Restored) ||
                (Restored!=TEXT("accessible") && Restored!=TEXT("consolidated"))))
            { Error=TEXT("The retained seal cannot restore an invalid prior classification."); return false; }
            State->RemoveField(TEXT("access_before_seal"));
        }
        const FString Access=D->Operation==EOGMemoryOperation::Seal?TEXT("sealed"):
            D->Operation==EOGMemoryOperation::Destroy?TEXT("destroyed"):
            D->Operation==EOGMemoryOperation::Revise?TEXT("revised"):
            D->Operation==EOGMemoryOperation::Restore?Restored:
            D->bConsolidateInputProjection?TEXT("consolidated"):PreviousAccess;
        if (ReviewId.IsValid() && !D->bConsolidateInputProjection)
        {
            const TSharedPtr<FJsonObject>* Old=nullptr; auto Used=MakeShared<FJsonObject>();
            if (State->TryGetObjectField(TEXT("reviewed_inputs"),Old)) Used->Values=(*Old)->Values;
            Used->SetStringField(DefinitionId.ToString(),ReceiptId.ToString());
            State->SetObjectField(TEXT("reviewed_inputs"),Used);
        }
        State->SetStringField(TEXT("access_state"),Access); State->SetStringField(TEXT("last_operation_receipt"),ReceiptId.ToString());
        Integer(State,TEXT("updated_tick"),Tick); Row.StateJson=Json(State);
        if (!Store.UpsertSemanticMemory(Row,Tick,Error)) return false;
    }
    if (OutMemory.IsValid())
    {
        FOGSemanticMemoryRecord Output; Output.MemoryId=OutMemory; Output.OwnerEntityId=Owner;
        Output.MemoryTypeId=D->OutputMemoryTypeId; Output.SourceEventId=ReceiptId; Output.SalienceBps=D->OutputSalienceBps;
        auto State=MakeShared<FJsonObject>(); State->SetObjectField(TEXT("semantic_value"),Semantic);
        TArray<TSharedPtr<FJsonValue>> References;
        bool CommonSubject=true;
        const auto FirstSubject=Rows[0].SubjectEntityId;
        for (const auto& Row:Rows)
        {
            References.Add(MakeShared<FJsonValueString>(Row.MemoryId.ToString()));
            CommonSubject&=Row.SubjectEntityId==FirstSubject;
        }
        // A recollection about several people is not a new claim about
        // whichever of them happened to sort first by memory GUID.
        if (CommonSubject && Subjects.Num()==1 && Subjects.Contains(FirstSubject.ToString())) Output.SubjectEntityId=FirstSubject;
        TArray<FString> Ordered=Subjects.Array(); Ordered.Sort(); TArray<TSharedPtr<FJsonValue>> Named;
        for (const auto& Subject:Ordered) Named.Add(MakeShared<FJsonValueString>(Subject));
        State->SetArrayField(TEXT("semantic_subjects"),Named); WriteLineage(State,Lineage);
        State->SetArrayField(TEXT("semantic_sources"),References); State->SetStringField(TEXT("access_state"),TEXT("accessible"));
        State->SetStringField(TEXT("consolidation_rule"),DefinitionId.ToString()); Integer(State,TEXT("updated_tick"),Tick);
        Output.StateJson=Json(State); if (!Store.UpsertSemanticMemory(Output,Tick,Error)) return false;
    }
    // Removing access changes the individual's available beliefs; it never erases their historical sources.
    for (const auto& Belief:Beliefs) { int64 Due=-1; if (!AdvanceKnowledgeBelief(Belief,Tick,Due,Error)) return false; }
    if (D->Operation==EOGMemoryOperation::Revise)
    {
        for (const auto& Item:InputStates)
        {
            const auto Old=Item->AsObject()->GetObjectField(TEXT("semantic_state")); const auto BeliefId=Id(Old,TEXT("belief_id"));
            const auto ClaimId=Id(Old,TEXT("claim_id")); if (!BeliefId.IsValid() || !ClaimId.IsValid()) continue;
            TSharedPtr<FJsonObject> Belief,Claim;
            if (!Read(Store,BeliefId,TEXT("knowledge_belief"),Found,Belief,Error) || !Found ||
                !Read(Store,ClaimId,TEXT("knowledge_claim"),Found,Claim,Error) || !Found) return false;
            bool Changed=false;
            if (!AddClaim(Store,Owner,Id(Claim,TEXT("subject_id")),FName(*Claim->GetStringField(TEXT("fact_key"))),
                Event.PrimaryEntity,ReceiptId,ReceiptId,DefinitionId,Semantic,FName(*Claim->GetStringField(TEXT("belief_state"))),
                static_cast<int32>(Claim->GetNumberField(TEXT("confidence"))),static_cast<int32>(Claim->GetNumberField(TEXT("priority"))),
                0,Belief->GetObjectField(TEXT("policy")),D->OutputMemoryTypeId,D->OutputSalienceBps,
                FOGContentId(Claim->GetStringField(TEXT("language_id"))),Tick,Changed,Error)) return false;
        }
    }
    return Tx.Commit();
}

bool FOGCharacterWorldStateService::AdvanceKnowledgeProfile(const FOGEntityId& Runtime,int64 Tick,int64& Next,
    FString& Error,FOGOptionalPackageHost* Host)
{
    Next=-1; Transaction Tx(Store,Error); bool Found=false; TSharedPtr<FJsonObject> State;
    int64 Due=0,Interval=0,Sequence=0;
    if (!Tx || !Read(Store,Runtime,TEXT("knowledge_runtime"),Found,State,Error) || !Found ||
        !Integer(State,TEXT("next_due_tick"),Due,Error) || !Integer(State,TEXT("review_interval"),Interval,Error) ||
        !Integer(State,TEXT("sequence"),Sequence,Error)) return false;
    if (State->GetStringField(TEXT("status"))!=TEXT("active") || Due<0) return Tx.Commit();
    if (Tick<Due) { Next=Due; return Tx.Commit(); }
    if (Sequence<0 || Sequence==MAX_int64) { Error=TEXT("Knowledge review sequence exhausted."); return false; }
    if (!ProfileMatches(Store,Runtime,State,Tick,Host,Error)) return false;
    const auto Owner=Id(State,TEXT("owner_id"));
    FReviewCauses Causes(Store,Runtime,State,Tick,Error); FOGWorldEvent CausalEvent; TSharedPtr<FJsonObject> Perceived;
    if (!Causes.Begin(CausalEvent,Perceived)) return false;
    const auto RetainedSource=Id(State,TEXT("review_source_event_id"));
    const auto ReviewId=Stable(TEXT("knowledge_review:")+Runtime.ToString()+TEXT(":")+LexToString(Sequence));
    auto Review=MakeShared<FJsonObject>(); Review->SetStringField(TEXT("profile_id"),Runtime.ToString());
    Integer(Review,TEXT("sequence"),Sequence); Integer(Review,TEXT("review_tick"),Tick);
    if (RetainedSource.IsValid())
    {
        Review->SetStringField(TEXT("review_source_event_id"),RetainedSource.ToString());
        Review->SetBoolField(TEXT("source_accessible"),Perceived.IsValid());
    }
    if (!Emit(Store,ReviewId,TEXT("knowledge.reviewed"),Owner,Runtime,Tick,Review,Error)) return false;
    for (const auto& Rule:State->GetArrayField(TEXT("consolidation_rules")))
    {
        if (RetainedSource.IsValid() && !Perceived) break;
        auto* D=Definition<UOGSemanticMemoryOperationDefinition>(FOGContentId(Rule->AsString()),Error);
        if (!D || D->Operation!=EOGMemoryOperation::Consolidate)
        { if (Error.IsEmpty()) Error=TEXT("Knowledge profiles cannot invent passive forgetting or other memory mutations."); return false; }
        const bool UseObservation=RetainedSource.IsValid() &&
            (D->SourceEventTypes.IsEmpty() || D->SourceEventTypes.Contains(CausalEvent.EventType));
        const auto SemanticSource=UseObservation?RetainedSource:ReviewId;
        if (!UseObservation && !D->SourceEventTypes.IsEmpty() && !D->SourceEventTypes.Contains(TEXT("knowledge.reviewed"))) continue;
        TArray<FOGEntityId> Inputs; bool NewMeaning=false;
        const auto RuleId=D->DefinitionId.ToString();
        TMap<FOGEntityId,TSet<FOGEntityId>> VerifiedInputs;
        if (!VisitAccessibleMemories(Store,Owner,Tick,[&](const FOGSemanticMemoryRecord& Memory,
            const TSharedPtr<FJsonObject>& Meaning,bool&)
        {
            if (!D->InputMemoryTypes.IsEmpty() && !D->InputMemoryTypes.Contains(Memory.MemoryTypeId)) return true;
            TSet<FString> Lineage;
            if (!MemoryLineage(Meaning,Lineage,Error)) return false;
            // Keep the summary when its originals are compacted. If they
            // remain directly visible, do not repeatedly fold their summary
            // back into the same originals.
            if (!D->bConsolidateInputProjection && Lineage.Contains(RuleId)) return true;
            const TSharedPtr<FJsonObject>* Used=nullptr;
            if (Meaning->HasField(TEXT("reviewed_inputs")) && !Meaning->TryGetObjectField(TEXT("reviewed_inputs"),Used))
            { Error=TEXT("A retained memory lost its prior consolidation receipts."); return false; }
            const bool Processed=Used && (*Used)->HasField(RuleId);
            if (Processed && !ReviewedInput(Store,Owner,Id(*Used,*RuleId),RuleId,Memory.MemoryId,Tick,VerifiedInputs,Error)) return false;
            NewMeaning|=!Processed && !Lineage.Contains(RuleId);
            Inputs.Add(Memory.MemoryId);
            return true;
        },Error)) return false;
        if (Inputs.IsEmpty() || !NewMeaning) continue;
        FOGEntityId Output;
        if (!ApplyMemoryOperationInternal(Owner,Inputs,D->DefinitionId,SemanticSource,
            Stable(ReviewId.ToString()+TEXT(":")+D->DefinitionId.ToString()),Tick,Output,Error,Host,ReviewId)) return false;
    }
    bool Pending=false;
    if (!Causes.Complete(ReviewId,Pending)) return false;
    if (!Pending && Interval>0 && Interval>MAX_int64-Tick) { Error=TEXT("Knowledge review exceeds canonical time."); return false; }
    Next=Pending?Tick:(Interval>0?Tick+Interval:-1);
    Integer(State,TEXT("next_due_tick"),Next); Integer(State,TEXT("sequence"),Sequence+1);
    Integer(State,TEXT("updated_tick"),Tick);
    return Store.UpsertEntity(Runtime,TEXT("knowledge_runtime"),Tick,Json(State),Error) && Tx.Commit();
}
