#include "World/OGCharacterWorldStateService.h"
#include "World/OGExistentialContinuity.h"
#include "OGContinuityAdmission.h"
#include "World/OGSovereigntyService.h"
#include "World/OGRealityGraphService.h"
#include "World/OGSharedWorldStateService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGStrategicOutcomeScope.h"
#include "Combat/OGCombatVitalityService.h"
#include "Runtime/OGReportService.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Random/OGDeterministicRng.h"
#include "Content/OGSystemBindingComponent.h"
#include "OGSovereigntyJson.h"
#include "OGIndividualProvenance.h"

using namespace OGSovereigntyJson;

namespace
{
FOGEntityId LifeKey(const FOGEntityId& Entity) { return StableId(TEXT("individual_lifecycle"),Entity.ToString()); }
FOGEntityId ContractKey(const FOGEntityId& Entity) { return StableId(TEXT("individual_contract"),Entity.ToString()); }
FOGEntityId FollowupCause(const FOGEntityId& Transition,int64 Due)
{ return StableId(TEXT("individual_followup_due"),Transition.ToString()+TEXT(":")+LexToString(Due)); }
// Preserve the historical causal key: the application marker also binds the exact
// relationship rule. Even a blocked attempt with no state must remain idempotent.
FOGEntityId RelationshipKey(FOGEntityId A,FOGEntityId B,const FOGContentId& Type,bool Symmetric)
{
    if (Symmetric && A.ToString()>B.ToString()) Swap(A,B);
    return StableId(TEXT("relationship_state"),A.ToString()+TEXT(":")+B.ToString()+TEXT(":")+Type.ToString());
}
// A pre-split row may contain surviving facts from several rules. The last
// row direction is not evidence that every earlier fact shared it. Keep
// ambiguous originals intact rather than exposing or relabelling them.
bool LegacyFactsMatch(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& State,const FOGEntityId& First,
    const FOGEntityId& Second,const FOGContentId& Type,bool Symmetric,int64 Tick,FString& Error)
{
    const TSharedPtr<FJsonObject>* Facts=nullptr; const TSharedPtr<FJsonObject>* LastRule=nullptr;
    if (!State->TryGetObjectField(TEXT("facts"),Facts) || !State->TryGetObjectField(TEXT("provenance"),LastRule)) return false;
    TSet<FOGEntityId> Confirmed;
    for (const auto& Pair:(*Facts)->Values)
    {
        FOGEntityId IdOfReceipt;
        if (!Pair.Value || Pair.Value->Type!=EJson::Object || !Id(Pair.Value->AsObject(),TEXT("receipt_id"),IdOfReceipt)) return false;
        if (Confirmed.Contains(IdOfReceipt)) continue;
        FOGWorldEvent Receipt; bool Found=false; TSharedPtr<FJsonObject> Source;
        FOGEntityId A,B; FString SavedType;
        if (!Store.TryReadWorldEvent(IdOfReceipt,Found,Receipt,Error) || !Found || Receipt.WorldTick<0 || Receipt.WorldTick>Tick ||
            Receipt.EventType!=TEXT("relationship.resolved") || !Read(Receipt.PayloadJson,Source,Error) ||
            !Id(Source,TEXT("first_id"),A) || !Id(Source,TEXT("second_id"),B) || A!=Receipt.PrimaryEntity ||
            !((A==First && B==Second) || (Symmetric && A==Second && B==First)) ||
            !Source->TryGetStringField(TEXT("relationship_type_id"),SavedType) || SavedType!=Type.ToString()) return false;
        if (Source->HasField(TEXT("symmetric")))
        {
            bool Mutual=false;
            if (!Source->TryGetBoolField(TEXT("symmetric"),Mutual) || Mutual!=Symmetric) return false;
        }
        else
        {
            const TSharedPtr<FJsonObject>* Recorded=nullptr;
            if (!Source->TryGetObjectField(TEXT("definition_provenance"),Recorded)) return false;
            if (!OGIndividualProvenance::Same(*Recorded,*LastRule))
            {
                FString RuleName;
                if (!Source->TryGetStringField(TEXT("rule_id"),RuleName)) return false;
                auto* Library=UOGDefinitionLibrary::Get(); TSharedPtr<FJsonObject> Actual;
                auto* Rule=Library?Cast<UOGIndividualRelationshipRuleDefinition>(Library->Resolve(
                    UOGIndividualRelationshipRuleDefinition::SystemId(),FOGContentId(RuleName))):nullptr;
                if (!Rule || Rule->bSymmetric!=Symmetric || Rule->RelationshipTypeId!=Type ||
                    !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,nullptr,Actual,Error) ||
                    !OGIndividualProvenance::Same(*Recorded,Actual)) return false;
            }
        }
        Confirmed.Add(IdOfReceipt);
    }
    return true;
}
// A directed A->B and a mutual A<->B used to alias when A sorted first.
// Keep the identity of every existing matching row (reports refer to it).
// Newly created mutual rows and directed rows displaced by retained mutual
// state use separate keys. Never copy facts from the other relationship.
bool LoadRelationship(IOGWorldStore& Store,const FOGEntityId& First,const FOGEntityId& Second,
    const FOGContentId& Type,bool Symmetric,int64 Tick,FOGEntityId& Key,bool& Found,
    TSharedPtr<FJsonObject>& State,FString& Error)
{
    Key=RelationshipKey(First,Second,Type,Symmetric);
    const auto Legacy=Key;
    auto ReadRow=[&](bool& Mutual)
    {
        if (!Load(Store,Key,TEXT("relationship_state"),Found,State,Error)) return false;
        if (!Found) return true;
        FOGEntityId A,B; FString SavedType;
        if (!Id(State,TEXT("first_id"),A) || !Id(State,TEXT("second_id"),B) ||
            !State->TryGetStringField(TEXT("type_id"),SavedType) || SavedType!=Type.ToString() ||
            !State->TryGetBoolField(TEXT("symmetric"),Mutual) ||
            !((A==First && B==Second) || (Mutual && A==Second && B==First) ||
                (Symmetric && Key==Legacy && A==Second && B==First)) ||
            (Key==Legacy && RelationshipKey(A,B,Type,Mutual)!=Legacy))
        { Error=TEXT("Retained relationship identity does not match its participants, type or direction."); return false; }
        return true;
    };
    bool Mutual=false;
    if (!ReadRow(Mutual)) return false;
    if ((Found && Mutual!=Symmetric) || (!Found && Symmetric))
    {
        Key=StableId(Symmetric?TEXT("relationship_mutual"):TEXT("relationship_directed"),Legacy.ToString());
        if (!ReadRow(Mutual)) return false;
        if (Found && Mutual!=Symmetric)
        { Error=TEXT("A retained relationship belongs to a different direction."); return false; }
    }
    int64 Updated=0;
    if (Found && (!Integer(State,TEXT("updated_world_tick"),Updated,-1) || Updated<0 || Updated>Tick))
    { Error=TEXT("Relationship facts require their retained causal chronology."); return false; }
    bool DirectionBound=false;
    if (Found && Key==Legacy && (!State->TryGetBoolField(TEXT("direction_bound"),DirectionBound) || !DirectionBound) &&
        !LegacyFactsMatch(Store,State,First,Second,Type,Symmetric,Updated,Error))
    { if (Error.IsEmpty()) Error=TEXT("Historical relationship facts cannot be attributed to one direction. Original state is unchanged."); return false; }
    return true;
}
bool Flag(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key)
{ bool Value=false; Object->TryGetBoolField(Key,Value); return Value; }
bool CharacterKind(FName Kind)
{ return Kind==TEXT("npc") || Kind==TEXT("character_manifestation") || Kind==TEXT("ruler"); }
bool Event(IOGWorldStore& Store,const FOGEntityId& Id,int64 Tick,FOGWorldEvent& Out,TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    bool Found=false;
    if (!Id.IsValid() || !Store.TryReadWorldEvent(Id,Found,Out,Error) || !Found || Out.WorldTick>Tick || Out.WorldTick<0)
    { if (Error.IsEmpty()) Error=TEXT("Individual consequences require an actual resolved canonical event at this chronology."); return false; }
    return Read(Out.PayloadJson,Payload,Error);
}
bool Mentions(const FOGWorldEvent& Event,const FOGEntityId& Entity)
{ return Entity.IsValid() && (Event.PrimaryEntity==Entity || Event.RelatedEntities.Contains(Entity)); }
bool RootCause(IOGWorldStore& Store,const FOGWorldEvent& Source,const TSharedPtr<FJsonObject>& Payload,int64 Tick,
    FOGEntityId& Out,FString& Error)
{
    FOGWorldEvent Cursor=Source; auto Current=Payload; TSet<FOGEntityId> Seen;
    for (;;)
    {
        if (Seen.Contains(Cursor.EventId)) { Error=TEXT("Canonical individual provenance contains a causal cycle."); return false; }
        Seen.Add(Cursor.EventId);
        FOGEntityId Declared;
        if (!Id(Current,TEXT("root_cause_event_id"),Declared,false)) return false;
        if (Declared.IsValid() && Cursor.RelatedEntities.Contains(Declared))
        {
            FOGWorldEvent Root; TSharedPtr<FJsonObject> RootPayload;
            if (!Event(Store,Declared,Tick,Root,RootPayload,Error)) return false;
            Out=Declared; return true;
        }
        const bool Derived=Cursor.EventType==TEXT("individual.generated") || Cursor.EventType==TEXT("individual.promoted") || Cursor.EventType==TEXT("individual.state_changed") ||
            Cursor.EventType==TEXT("individual.died") || Cursor.EventType==TEXT("individual.revived") ||
            Cursor.EventType==TEXT("individual.existentially_destroyed") || Cursor.EventType==TEXT("individual.regressed") ||
            Cursor.EventType==TEXT("individual.reincarnated") || Cursor.EventType==TEXT("individual.terminated") ||
            Cursor.EventType==TEXT("individual.recruited") || Cursor.EventType==TEXT("individual.released") ||
            Cursor.EventType==TEXT("individual.heroified") || Cursor.EventType==TEXT("relationship.resolved") ||
            Cursor.EventType==TEXT("individual.rule_blocked") || Cursor.EventType==TEXT("relationship.blocked");
        if (!Derived) { Out=Cursor.EventId; return true; }
        FOGEntityId Parent;
        if (!Id(Current,TEXT("source_event_id"),Parent,false)) return false;
        if (!Parent.IsValid() || !Cursor.RelatedEntities.Contains(Parent)) { Out=Cursor.EventId; return true; }
        if (!Event(Store,Parent,Tick,Cursor,Current,Error)) return false;
    }
}
struct FCausalRule
{
    FOGEntityId Root,Marker;
    TSharedPtr<FJsonObject> State;
    bool Found=false;
};
bool CausalRule(IOGWorldStore& Store,const FOGWorldEvent& Source,const TSharedPtr<FJsonObject>& Payload,
    FName System,const FOGContentId& Rule,const FOGEntityId& Subject,int64 Tick,const FOGEntityId& Action,
    FCausalRule& Out,FString& Error)
{
    Out={};
    if (Action.IsValid()) Out.Root=Action;
    else if (!RootCause(Store,Source,Payload,Tick,Out.Root,Error)) return false;
    Out.Marker=StableId(TEXT("individual_causal_application"),Out.Root.ToString()+TEXT(":")+System.ToString()+TEXT(":")+Rule.ToString()+TEXT(":")+Subject.ToString());
    if (!Load(Store,Out.Marker,TEXT("individual_causal_application"),Out.Found,Out.State,Error)) return false;
    if (!Out.Found)
    {
        Out.State->SetStringField(TEXT("root_cause_event_id"),Out.Root.ToString()); Out.State->SetStringField(TEXT("rule_system"),System.ToString());
        Out.State->SetStringField(TEXT("rule_id"),Rule.ToString()); Out.State->SetStringField(TEXT("subject_key"),Subject.ToString());
        Out.State->SetStringField(TEXT("source_event_id"),Source.EventId.ToString());
    }
    return true;
}
bool MarkCausalRule(IOGWorldStore& Store,const FCausalRule& Causal,FName Status,const FOGEntityId& Receipt,int64 Tick,FString& Error)
{
    Causal.State->SetStringField(TEXT("status"),Status.ToString()); Causal.State->SetStringField(TEXT("receipt_id"),Receipt.ToString());
    PutInteger(Causal.State,TEXT("updated_world_tick"),Tick);
    return Save(Store,Causal.Marker,TEXT("individual_causal_application"),Tick,Causal.State,Error);
}
using OGContinuityAdmission::Participant;
bool CurrentTick(const IOGWorldStore& Store,int64& Tick,FString& Error)
{
    if (Tick!=MAX_int64) return Tick>=0;
    bool Found=false; TSharedPtr<FJsonObject> Clock;
    if (!Load(Store,FOGCanonicalClockRuntime::ClockEntityId(),TEXT("runtime.canonical_clock"),Found,Clock,Error) || !Found ||
        !Integer(Clock,TEXT("world_tick"),Tick) || Tick<0)
    { if (Error.IsEmpty()) Error=TEXT("Individual projection requires the existing canonical clock."); return false; }
    return true;
}
bool LocalDeadline(IOGWorldStore& Store,const FOGEntityId& Location,int64 Tick,int64 Duration,int64& Due,FString& Error)
{
    FOGEntityId Reality,Time; FOGLocalTimeProjection Start,Projection;
    if (Duration<=0 || !FOGRealityGraphService(Store).ResolveLocationRealityTime(Location,Tick,Reality,Time,Error) ||
        !FOGWorldTimeService(Store).ProjectCanonicalTick(Time,Tick,Start,Error)) return false;
    if (Start.LocalTick>MAX_int64-Duration) { Error=TEXT("Individual recovery exceeds representable local chronology."); return false; }
    const int64 Target=Start.LocalTick+Duration; int64 Low=Tick,High=Tick,Step=1;
    do
    {
        if (High==MAX_int64) { Error=TEXT("Individual recovery has no representable canonical deadline."); return false; }
        Low=High; High=Step>MAX_int64-High?MAX_int64:High+Step; Step=Step>MAX_int64/2?MAX_int64:Step*2;
        if (!FOGWorldTimeService(Store).ProjectCanonicalTick(Time,High,Projection,Error)) return false;
    } while (Projection.LocalTick<Target);
    while (High-Low>1)
    {
        const int64 Middle=Low+(High-Low)/2;
        if (!FOGWorldTimeService(Store).ProjectCanonicalTick(Time,Middle,Projection,Error)) return false;
        if (Projection.LocalTick>=Target) High=Middle; else Low=Middle;
    }
    Due=High; return true;
}
FName LifeEvent(EOGIndividualLifeTransition Kind)
{
    switch (Kind)
    {
    case EOGIndividualLifeTransition::Promote: return TEXT("individual.promoted");
    case EOGIndividualLifeTransition::Die: return TEXT("individual.died");
    case EOGIndividualLifeTransition::Resurrect: return TEXT("individual.revived");
    case EOGIndividualLifeTransition::Recruit: return TEXT("individual.recruited");
    case EOGIndividualLifeTransition::Release: return TEXT("individual.released");
    case EOGIndividualLifeTransition::Heroify: return TEXT("individual.heroified");
    case EOGIndividualLifeTransition::ExistentialDestroy: return TEXT("individual.existentially_destroyed");
    case EOGIndividualLifeTransition::Regress: return TEXT("individual.regressed");
    case EOGIndividualLifeTransition::Reincarnate: return TEXT("individual.reincarnated");
    case EOGIndividualLifeTransition::Terminate: return TEXT("individual.terminated");
    default: return TEXT("individual.state_changed");
    }
}
bool ExecuteEffects(const TArray<FOGWorldStrategicEventEffect>& Effects,const FOGWorldStrategicEffectExecutor& Execute,
    const FOGStrategicRuleContext& Context,const FOGEntityId& Request,bool& Succeeded,FString& Reason,FString& Error)
{
    Succeeded=true; Reason.Reset(); if (Effects.IsEmpty()) return true;
    if (!Execute) { Error=TEXT("The individual consequence has no authoritative gameplay executor."); return false; }
    if (!Execute(Effects,Context,Request,Succeeded,Reason,Error)) return false;
    return true;
}
bool Blocked(IOGWorldStore& Store,FTransaction& Attempt,FName Type,const FOGEntityId& Subject,
    const FOGEntityId& Source,const FOGContentId& Rule,const FOGEntityId& Request,int64 Tick,
    const FString& Reason,const FOGEntityId& Owner,const FCausalRule& Causal,FString& Error)
{
    if (!Attempt.Rollback()) return false;
    FTransaction ReceiptTransaction(Store,Error); if (!ReceiptTransaction) return false;
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("rule_id"),Rule.ToString());
    Payload->SetStringField(TEXT("source_event_id"),Source.ToString()); Payload->SetStringField(TEXT("attempt_request_id"),Request.ToString());
    Payload->SetStringField(TEXT("reason"),Reason.IsEmpty()?TEXT("The authored consequence could not be fulfilled."):Reason);
    Payload->SetStringField(TEXT("root_cause_event_id"),Causal.Root.ToString());
    Payload->SetBoolField(TEXT("effects_applied"),false);
    const auto ReceiptId=StableId(TEXT("individual_blocked_attempt"),Request.ToString()+TEXT(":")+LexToString(Tick)+TEXT(":")+Reason);
    bool Replayed=false;
    if (!Receipt(Store,ReceiptId,Type,Subject,Tick,Payload,Replayed,Error)) return false;
    if (!Replayed)
    {
        if (!Emit(Store,ReceiptId,Type,Subject,Tick,Payload,{Source,Owner,Causal.Root},Error)) return false;
        if (Owner.IsValid())
        {
            FOGEntityId Report;
            if (!FOGReportService(Store).CreateReport(Owner,ReceiptId,TEXT("individual"),0,Tick,Write(Payload),Report,Error)) return false;
        }
    }
    if (!MarkCausalRule(Store,Causal,TEXT("blocked"),ReceiptId,Tick,Error)) return false;
    return ReceiptTransaction.Commit();
}
void AppendBiography(const TSharedPtr<FJsonObject>& Life,const FOGEntityId& Receipt,const FOGEntityId& Source,
    const FOGContentId& Rule,int64 Tick,const TSharedPtr<FJsonObject>& Fact)
{
    TArray<TSharedPtr<FJsonValue>> History; const TArray<TSharedPtr<FJsonValue>>* Existing=nullptr;
    if (Life->TryGetArrayField(TEXT("history"),Existing)) History=*Existing;
    auto Entry=MakeShared<FJsonObject>(); Entry->SetStringField(TEXT("receipt_id"),Receipt.ToString());
    Entry->SetStringField(TEXT("source_event_id"),Source.ToString()); Entry->SetStringField(TEXT("rule_id"),Rule.ToString());
    PutInteger(Entry,TEXT("world_tick"),Tick); Entry->SetObjectField(TEXT("fact"),Fact);
    History.Add(MakeShared<FJsonValueObject>(Entry)); Life->SetArrayField(TEXT("history"),History);
}
bool TransitionApplies(const FOGWorldIndividualView& Before,const UOGIndividualLifecycleRuleDefinition& Rule)
{
    const bool NewIncarnation=Rule.Transition==EOGIndividualLifeTransition::Regress || Rule.Transition==EOGIndividualLifeTransition::Reincarnate;
    if (Before.LifeState==TEXT("terminal")) return Rule.Transition==EOGIndividualLifeTransition::History;
    if (Rule.Transition==EOGIndividualLifeTransition::Terminate) return Before.LifeState==TEXT("existentially_destroyed");
    if (Rule.Transition==EOGIndividualLifeTransition::ExistentialDestroy) return Before.LifeState!=TEXT("existentially_destroyed");
    if (NewIncarnation) return true; // Its surviving route and real effects qualify below.
    if (Before.LifeState==TEXT("existentially_destroyed") && Rule.Transition!=EOGIndividualLifeTransition::Resurrect &&
        Rule.Transition!=EOGIndividualLifeTransition::History) return false;
    if (Rule.Transition==EOGIndividualLifeTransition::Die && Before.LifeState==TEXT("dead")) return false;
    if (Before.LifeState==TEXT("dead") && Rule.Transition!=EOGIndividualLifeTransition::Resurrect &&
        Rule.Transition!=EOGIndividualLifeTransition::Heroify && Rule.Transition!=EOGIndividualLifeTransition::History) return false;
    if (Rule.Transition==EOGIndividualLifeTransition::Resurrect && Before.LifeState!=TEXT("dead") && Before.LifeState!=TEXT("existentially_destroyed")) return false;
    if (Rule.Transition==EOGIndividualLifeTransition::Heroify &&
        (Before.LifeState!=TEXT("dead") || !Before.DeathEventId.IsValid())) return false;
    if ((Rule.Transition==EOGIndividualLifeTransition::Recruit || Rule.Transition==EOGIndividualLifeTransition::Release) &&
        !Before.bUniqueWorldIndividual) return false;
    if (Rule.Transition==EOGIndividualLifeTransition::Promote)
        return Before.EntityKind==TEXT("npc") && !(Before.bPromoted && Before.SimulationTierId==Rule.SimulationTierId &&
            (!Rule.SystemBindingId.IsValid() || Before.SystemBindingId==Rule.SystemBindingId));
    return true;
}
bool CanPay(IOGWorldStore& Store,const FOGEntityId& Owner,const TArray<FOGProjectResourceCost>& Costs,
    int64 Tick,bool& Affordable,TArray<TSharedPtr<FJsonValue>>& Selected,FString& Error)
{
    Affordable=true; TMap<FOGContentId,int64> Totals;
    for (const auto& Cost:Costs) Totals.FindOrAdd(Cost.ResourceId)+=Cost.Amount;
    TArray<FOGContentId> Keys; Totals.GetKeys(Keys); Keys.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Resource:Keys)
    {
        const int64 Amount=Totals.FindChecked(Resource); if (Amount<=0) continue;
        bool Found=false; int64 Balance=0;
        if (!Store.TryReadResourceBalance(Owner,Resource,Found,Balance,Error,Tick)) return false;
        Affordable&=Balance>=Amount;
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("owner_id"),Owner.ToString());
        Row->SetStringField(TEXT("resource_id"),Resource.ToString()); PutInteger(Row,TEXT("amount"),Amount);
        PutInteger(Row,TEXT("available"),Balance); Selected.Add(MakeShared<FJsonValueObject>(Row));
    }
    return true;
}
bool ReceiptEffects(const TArray<FOGWorldStrategicEventEffect>& Effects,const FOGStrategicRuleContext& Context,
    const TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    for (const auto& Effect:Effects)
    {
        FName Field=Effect.Kind;
        if (Field==TEXT("individual_origin")) Field=TEXT("individual_origins");
        if (Field!=TEXT("territorial_outcomes") && Field!=TEXT("facility_outcomes") && Field!=TEXT("geography_outcomes") &&
            Field!=TEXT("individual_origins")) continue;
        TSharedPtr<FJsonObject> Operands; if (!Read(Effect.PayloadJson,Operands,Error)) return false;
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr; TArray<TSharedPtr<FJsonValue>> Singular;
        if (Effect.Kind==TEXT("individual_origin") && !Operands->HasField(TEXT("outcomes")))
        { Singular.Add(MakeShared<FJsonValueObject>(Operands)); Rows=&Singular; }
        else if (!Operands->TryGetArrayField(TEXT("outcomes"),Rows))
        { Error=TEXT("Individual receipt-backed effects require their exact authored outcome array."); return false; }
        FString Array; FJsonSerializer::Serialize(*Rows,TJsonWriterFactory<>::Create(&Array));
        TArray<TSharedPtr<FJsonValue>> Resolved,Combined;
        if (!FOGStrategicOutcomeScope::ResolveArray(Array,Context,Resolved,Error)) return false;
        if (Payload->TryGetArrayField(Field.ToString(),Rows)) Combined=*Rows;
        Combined.Append(Resolved); Payload->SetArrayField(Field.ToString(),Combined);
    }
    return true;
}
FOGEntityId Bound(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,const FOGStrategicRuleContext& Context)
{
    FString Value; if (!Object->TryGetStringField(Key,Value)) return {};
    return FOGStrategicRuleExecution::ResolveEntity(Value.StartsWith(TEXT("$"))?Value.Mid(1):Value,Context);
}
void AppendValues(const TSharedPtr<FJsonObject>& Out,const TCHAR* Key,const TArray<TSharedPtr<FJsonValue>>& Values)
{
    TArray<TSharedPtr<FJsonValue>> Combined; const TArray<TSharedPtr<FJsonValue>>* Previous=nullptr;
    if (Out->TryGetArrayField(Key,Previous)) Combined=*Previous;
    Combined.Append(Values); Out->SetArrayField(Key,Combined);
}
bool Consequences(IOGWorldStore& Store,const TArray<FOGWorldStrategicEventEffect>& Effects,
    const TArray<FOGProjectResourceCost>& Costs,const FOGStrategicRuleContext& Context,
    const FOGEntityId& DirectlyAffected,int32 Requested,int32 Maximum,bool Protected,int64 LockedAt,
    const FOGEntityId& SourcePrimary,const TSharedPtr<FJsonObject>& ProjectedPayload,const TSharedPtr<FJsonObject>& Out,FString& Error)
{
    TSet<FOGEntityId> Affected; TArray<TSharedPtr<FJsonValue>> Selected; bool Affordable=false;
    if (!CanPay(Store,Context.ActorId,Costs,Context.WorldTick,Affordable,Selected,Error)) return false;
    if (!Affordable) return true;
    ProjectedPayload->SetArrayField(TEXT("consumed_resources"),Selected);
    if (DirectlyAffected.IsValid()) Affected.Add(DirectlyAffected);
    if (!Selected.IsEmpty()) Affected.Add(Context.ActorId);
    for (const auto& Effect:Effects)
    {
        TSharedPtr<FJsonObject> P;
        if (!Read(Effect.PayloadJson,P,Error)) return false;
        if (Effect.Kind==TEXT("resource_transfer"))
        {
            auto From=Bound(P,TEXT("from"),Context),To=Bound(P,TEXT("to"),Context); int64 Amount=0,Balance=0; FString Resource; bool Found=false;
            if (!From.IsValid() || !To.IsValid() || !Integer(P,TEXT("amount"),Amount) || Amount<=0 ||
                !P->TryGetStringField(TEXT("resource_id"),Resource)) return false;
            if (From==To) continue;
            if (!Store.TryReadResourceBalance(From,FOGContentId(Resource),Found,Balance,Error,Context.WorldTick)) return false;
            if (Balance<Amount) continue;
            auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("owner_id"),From.ToString());
            Row->SetStringField(TEXT("resource_id"),Resource); PutInteger(Row,TEXT("amount"),Amount); PutInteger(Row,TEXT("available"),Balance);
            Selected.Add(MakeShared<FJsonValueObject>(Row)); Affected.Add(From);
        }
    }
    TArray<FOGEntityId> Ordered=Affected.Array(); Ordered.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Owner:Ordered)
    {
        if (!Owner.IsValid()) continue;
        bool Found=false; FOGOfflineSimulationStateRecord Boundary;
        if (!Store.TryReadOfflineSimulationState(Owner,Found,Boundary,Error)) return false;
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("scope_id"),Owner.ToString());
        Row->SetNumberField(TEXT("requested_loss_bps"),Requested); Row->SetNumberField(TEXT("maximum_loss_bps"),Maximum);
        Row->SetBoolField(TEXT("protected_collapse"),Protected);
        Row->SetBoolField(TEXT("causally_locked"),LockedAt>=0 && Found && LockedAt<=Boundary.LastActiveWorldTick);
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    if (!FOGStrategicOutcomeScope::CollectEffectConsequences(Store,Effects,Context,SourcePrimary,ProjectedPayload,
        Requested,Maximum,Protected,Rows,Error,Context.PackageHost)) return false;
    AppendValues(Out,TEXT("consequence_scopes"),Rows); AppendValues(Out,TEXT("selected_costs"),Selected);
    return true;
}
bool ProjectedLife(IOGWorldStore& Store,const UOGIndividualLifecycleRuleDefinition& Rule,const FOGStrategicRuleContext& Context,
    const FOGWorldIndividualView& Before,const FOGEntityId& Source,TSharedPtr<FJsonObject>& Payload,FString& Error,
    const FOGEntityId& CausalAction=FOGEntityId())
{
    Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("entity_id"),Before.EntityId.ToString());
    Payload->SetStringField(TEXT("rule_id"),Rule.DefinitionId.ToString()); Payload->SetStringField(TEXT("source_event_id"),Source.ToString());
    FOGEntityId Root=CausalAction;
    if (!Root.IsValid())
    {
        FOGWorldEvent ActualSource; TSharedPtr<FJsonObject> SourcePayload;
        if (!Event(Store,Source,Context.WorldTick,ActualSource,SourcePayload,Error) ||
            !RootCause(Store,ActualSource,SourcePayload,Context.WorldTick,Root,Error)) return false;
    }
    Payload->SetStringField(TEXT("root_cause_event_id"),Root.ToString());
    Payload->SetStringField(TEXT("actor_id"),Context.ActorId.ToString()); Payload->SetStringField(TEXT("before_life_state"),Before.LifeState.ToString());
    const FString After=Rule.Transition==EOGIndividualLifeTransition::Die?TEXT("dead"):
        Rule.Transition==EOGIndividualLifeTransition::ExistentialDestroy?TEXT("existentially_destroyed"):
        Rule.Transition==EOGIndividualLifeTransition::Terminate?TEXT("terminal"):
        (Rule.Transition==EOGIndividualLifeTransition::Resurrect || Rule.Transition==EOGIndividualLifeTransition::Regress ||
        Rule.Transition==EOGIndividualLifeTransition::Reincarnate)?TEXT("alive"):Before.LifeState.ToString();
    Payload->SetStringField(TEXT("after_life_state"),After); Payload->SetStringField(TEXT("summary"),Rule.ReportSummary.ToString());
    if (Rule.Transition==EOGIndividualLifeTransition::Recruit || Rule.Transition==EOGIndividualLifeTransition::Release)
        Payload->SetStringField(TEXT("contract_ruler_id"),Context.ActorId.ToString());
    if (Rule.Transition==EOGIndividualLifeTransition::Heroify)
    {
        TArray<FOGHeroicRecord> Records; FOGEntityId RecordId;
        if (!Store.ListHeroicRecordsByIdentity(Rule.HeroicIdentityId,Records,Error)) return false;
        for (const auto& Record:Records)
            if (Record.SourceWorldEntityId==Before.EntityId && Record.DeathEventId==Before.DeathEventId && Record.PatternId==Rule.HeroicPatternId) RecordId=Record.RecordId;
        if (!RecordId.IsValid()) RecordId=StableId(TEXT("heroic_record"),Before.EntityId.ToString()+TEXT(":")+Before.DeathEventId.ToString()+
            TEXT(":")+Rule.HeroicIdentityId.ToString()+TEXT(":")+Rule.HeroicPatternId.ToString());
        Payload->SetStringField(TEXT("heroic_record_id"),RecordId.ToString()); Payload->SetStringField(TEXT("heroic_access_state"),Rule.HeroicAccessState.ToString());
    }
    TSharedPtr<FJsonObject> Biography,Provenance;
    if (!Read(Rule.BiographyFactJson,Biography,Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,Rule,Context.PackageHost,Provenance,Error)) return false;
    Payload->SetObjectField(TEXT("biography_fact"),Biography); Payload->SetObjectField(TEXT("definition_provenance"),Provenance);
    Payload->SetObjectField(TEXT("world_state_inputs"),Context.Evidence?Context.Evidence:MakeShared<FJsonObject>());
    if (!OGContinuityAdmission::Project(Rule,Before,Context,Payload,nullptr,Error)) return false;
    return ReceiptEffects(Rule.Effects,Context,Payload,Error);
}
bool RelationshipChanges(const UOGIndividualRelationshipRuleDefinition& Rule,const TSharedPtr<FJsonObject>& Before,
    const FOGEntityId& Source,const FOGEntityId& Request,int64 Tick,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    Out=MakeShared<FJsonObject>(); auto Facts=Child(Before,TEXT("facts"));
    for (const auto& Change:Rule.Facts)
    {
        TSharedPtr<FJsonObject> Fact;
        if (!Read(Change.PropertiesJson,Fact,Error)) return false;
        const TSharedPtr<FJsonObject>* Previous=nullptr; FString PreviousReceipt;
        if (Facts->TryGetObjectField(Change.FactId.ToString(),Previous) && (*Previous)->TryGetStringField(TEXT("receipt_id"),PreviousReceipt))
            Fact->SetStringField(TEXT("previous_receipt_id"),PreviousReceipt);
        Fact->SetStringField(TEXT("state"),Change.State.ToString()); Fact->SetStringField(TEXT("source_event_id"),Source.ToString());
        Fact->SetStringField(TEXT("receipt_id"),Request.ToString()); PutInteger(Fact,TEXT("updated_world_tick"),Tick);
        Out->SetObjectField(Change.FactId.ToString(),Fact);
    }
    return true;
}
bool ProjectedRelationship(IOGWorldStore& Store,const UOGIndividualRelationshipRuleDefinition& Rule,const FOGStrategicRuleContext& Context,
    const FOGEntityId& Source,const FOGEntityId& Request,TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("rule_id"),Rule.DefinitionId.ToString());
    Payload->SetStringField(TEXT("source_event_id"),Source.ToString()); Payload->SetStringField(TEXT("first_id"),Context.ActorId.ToString());
    Payload->SetStringField(TEXT("second_id"),Context.TargetId.ToString()); Payload->SetStringField(TEXT("relationship_type_id"),Rule.RelationshipTypeId.ToString());
    FOGEntityId Key; bool Found=false; TSharedPtr<FJsonObject> Current;
    if (!LoadRelationship(Store,Context.ActorId,Context.TargetId,Rule.RelationshipTypeId,Rule.bSymmetric,
        Context.WorldTick,Key,Found,Current,Error)) return false;
    Payload->SetStringField(TEXT("relationship_id"),Key.ToString());
    Payload->SetBoolField(TEXT("symmetric"),Rule.bSymmetric);
    FOGWorldEvent ActualSource; TSharedPtr<FJsonObject> SourcePayload; FOGEntityId Root;
    if (!Event(Store,Source,Context.WorldTick,ActualSource,SourcePayload,Error) ||
        !RootCause(Store,ActualSource,SourcePayload,Context.WorldTick,Root,Error)) return false;
    Payload->SetStringField(TEXT("root_cause_event_id"),Root.ToString());
    TSharedPtr<FJsonObject> Changes,Provenance;
    if (!RelationshipChanges(Rule,Child(Context.Facts,TEXT("relationship")),Source,Request,Context.WorldTick,Changes,Error) ||
        !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,Rule,Context.PackageHost,Provenance,Error)) return false;
    Payload->SetObjectField(TEXT("changed_facts"),Changes); Payload->SetObjectField(TEXT("definition_provenance"),Provenance);
    Payload->SetObjectField(TEXT("world_state_inputs"),Context.Evidence?Context.Evidence:MakeShared<FJsonObject>());
    return ReceiptEffects(Rule.Effects,Context,Payload,Error);
}
void OrderedDefinitions(UOGDefinitionLibrary& Library,FName System,UClass* Class,TArray<UDataAsset*>& Out)
{
    Library.List(System,Class,Out);
    Out.Sort([](const UDataAsset& A,const UDataAsset& B)
    {
        const auto* DA=Cast<UOGReusableDefinition>(&A); const auto* DB=Cast<UOGReusableDefinition>(&B);
        return DA && DB?DA->DefinitionId.ToString()<DB->DefinitionId.ToString():A.GetFName().LexicalLess(B.GetFName());
    });
}
bool LifeContext(IOGWorldStore& Store,const UOGIndividualLifecycleRuleDefinition& Rule,const FOGEntityId& Subject,
    const FOGWorldEvent& Source,const TSharedPtr<FJsonObject>& Payload,int64 Tick,
    FOGWorldIndividualView& View,FOGStrategicRuleContext& Context,bool& Eligible,FString& Error,FOGOptionalPackageHost* Host,
    const FOGEntityId& CausalAction=FOGEntityId())
{
    Eligible=false;
    if (!Rule.ValidateDefinition(Error) || !FOGCharacterWorldStateService(Store).ReadIndividual(Subject,Tick,View,Error)) return false;
    if (!Rule.SubjectKinds.Contains(View.EntityKind) || !Mentions(Source,Subject) || !TransitionApplies(View,Rule)) return true;
    FCausalRule Previous;
    if (!CausalRule(Store,Source,Payload,Rule.System,Rule.DefinitionId,Subject,Tick,CausalAction,Previous,Error)) return false;
    if (Previous.Found) return true;
    Context.ActorId=Participant(Rule.ActorBinding,Source,Payload,Subject);
    if (!Context.ActorId.IsValid() || !Mentions(Source,Context.ActorId)) return true;
    if ((Rule.Transition==EOGIndividualLifeTransition::Recruit && View.ContractRulerId.IsValid() && View.ContractRulerId!=Context.ActorId) ||
        (Rule.Transition==EOGIndividualLifeTransition::Release && View.ContractRulerId!=Context.ActorId)) return true;
    Context.SubjectId=Subject; Context.TargetId=Subject; Context.LocationId=View.LocationId;
    Context.WorldTick=Tick; Context.PackageHost=Host; Context.Evidence=MakeShared<FJsonObject>();
    if (Context.LocationId.IsValid())
    {
        bool Found=false; FOGLocationRecord Location;
        if (!Store.TryReadLocation(Context.LocationId,Found,Location,Error)) return false;
        if (Found) Context.TerritoryId=Location.TerritoryId;
    }
    if (!FOGCharacterWorldStateService(Store).BuildIndividualFacts(Subject,Tick,Context.Facts,Error)) return false;
    Context.Facts->SetObjectField(TEXT("source_outcome"),Payload);
    if (!Rule.ContinuityMechanismBinding.IsEmpty())
    {
        const auto Mechanism=Participant(Rule.ContinuityMechanismBinding,Source,Payload,Subject);
        if (!Mentions(Source,Mechanism)) return true;
        Context.Bindings.Add(TEXT("requested_continuity_mechanism"),Mechanism);
    }
    for (const auto& Role:Rule.ContinuityCompanionBindings)
    {
        const auto Intervener=Participant(Role.Value,Source,Payload,Subject);
        if (!Mentions(Source,Intervener)) return true;
        Context.Bindings.Add(Role.Key,Intervener);
    }
    if (!FOGStrategicRuleExecution::Evaluate(Store,Rule.EligibilityJson,Context,Eligible,Error)) return false;
    if (!Eligible) return true;
    return FOGExistentialContinuityService(Store).Qualify(Rule,View,Context,Eligible,Error);
}
bool AvailabilityLoss(const FOGWorldIndividualView& View,const UOGIndividualLifecycleRuleDefinition& Rule)
{
    if (Rule.Transition==EOGIndividualLifeTransition::Die || Rule.Transition==EOGIndividualLifeTransition::Release ||
        Rule.Transition==EOGIndividualLifeTransition::ExistentialDestroy || Rule.Transition==EOGIndividualLifeTransition::Terminate) return true;
    if (View.bAvailable && (Rule.Transition==EOGIndividualLifeTransition::Capture || Rule.Transition==EOGIndividualLifeTransition::Missing ||
        Rule.Transition==EOGIndividualLifeTransition::Incapacitate)) return true;
    TSharedPtr<FJsonObject> Changes; FString Ignored;
    if (!Read(Rule.ConditionChangesJson,Changes,Ignored) || !View.bAvailable) return false;
    bool Available=true; Changes->TryGetBoolField(TEXT("available"),Available);
    return !Available || Flag(Changes,TEXT("incapacitated")) || Flag(Changes,TEXT("captured")) || Flag(Changes,TEXT("missing"));
}
bool RelationshipContext(IOGWorldStore& Store,const UOGIndividualRelationshipRuleDefinition& Rule,
    const FOGWorldEvent& Source,const TSharedPtr<FJsonObject>& Payload,int64 Tick,
    FOGStrategicRuleContext& Context,bool& Eligible,FString& Error,FOGOptionalPackageHost* Host)
{
    Eligible=false;
    if (!Rule.ValidateDefinition(Error)) return false;
    const auto First=Participant(Rule.FirstParticipantBinding,Source,Payload,Source.PrimaryEntity);
    const auto Second=Participant(Rule.SecondParticipantBinding,Source,Payload,Source.PrimaryEntity);
    if (!Mentions(Source,First) || !Mentions(Source,Second) || First==Second) return true;
    FCausalRule Previous;
    if (!CausalRule(Store,Source,Payload,Rule.System,Rule.DefinitionId,RelationshipKey(First,Second,Rule.RelationshipTypeId,Rule.bSymmetric),Tick,{},Previous,Error)) return false;
    if (Previous.Found) return true;
    bool Found=false; FName Kind; FString State; int64 Revision=0;
    for (const auto& Entity:{First,Second})
    {
        if (!Store.TryReadEntity(Entity,Found,Kind,State,Revision,Error)) return false;
        if (!Found || !CharacterKind(Kind)) return true;
    }
    FOGWorldIndividualView View;
    if (!FOGCharacterWorldStateService(Store).ReadIndividual(First,Tick,View,Error)) return false;
    Context.ActorId=First; Context.SubjectId=First; Context.TargetId=Second; Context.LocationId=View.LocationId;
    Context.WorldTick=Tick; Context.PackageHost=Host; Context.Evidence=MakeShared<FJsonObject>();
    if (!FOGCharacterWorldStateService(Store).BuildIndividualFacts(First,Tick,Context.Facts,Error)) return false;
    TSharedPtr<FJsonObject> Other,Relationship; FString RelationshipJson;
    if (!FOGCharacterWorldStateService(Store).BuildIndividualFacts(Second,Tick,Other,Error) ||
        !FOGCharacterWorldStateService(Store).ReadRelationship(First,Second,Rule.RelationshipTypeId,Rule.bSymmetric,Tick,Found,RelationshipJson,Error) ||
        !Read(RelationshipJson,Relationship,Error)) return false;
    Context.Facts->SetObjectField(TEXT("source_outcome"),Payload); Context.Facts->SetObjectField(TEXT("other"),Other);
    Context.Facts->SetObjectField(TEXT("relationship"),Relationship);
    return FOGStrategicRuleExecution::Evaluate(Store,Rule.EligibilityJson,Context,Eligible,Error);
}
void AggregateScopes(const TSharedPtr<FJsonObject>& Object)
{
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Object->TryGetArrayField(TEXT("consequence_scopes"),Rows)) return;
    TMap<FString,TSharedPtr<FJsonObject>> Combined;
    for (const auto& Value:*Rows)
    {
        auto Row=Value->AsObject(); FString Scope;
        if (!Row || !Row->TryGetStringField(TEXT("scope_id"),Scope)) continue;
        auto* Existing=Combined.Find(Scope);
        if (!Existing) { Combined.Add(Scope,Row); continue; }
        const int32 Requested=static_cast<int32>((*Existing)->GetNumberField(TEXT("requested_loss_bps")))+
            static_cast<int32>(Row->GetNumberField(TEXT("requested_loss_bps")));
        (*Existing)->SetNumberField(TEXT("requested_loss_bps"),FMath::Min(10000,Requested));
        const int32 OldMaximum=static_cast<int32>((*Existing)->GetNumberField(TEXT("maximum_loss_bps")));
        const int32 NewMaximum=static_cast<int32>(Row->GetNumberField(TEXT("maximum_loss_bps")));
        (*Existing)->SetNumberField(TEXT("maximum_loss_bps"),OldMaximum>0 && NewMaximum>0?FMath::Min(OldMaximum,NewMaximum):FMath::Max(OldMaximum,NewMaximum));
        (*Existing)->SetBoolField(TEXT("protected_collapse"),Flag(*Existing,TEXT("protected_collapse")) || Flag(Row,TEXT("protected_collapse")));
        (*Existing)->SetBoolField(TEXT("causally_locked"),Flag(*Existing,TEXT("causally_locked")) && Flag(Row,TEXT("causally_locked")));
    }
    TArray<FString> Ordered; Combined.GetKeys(Ordered); Ordered.Sort(); TArray<TSharedPtr<FJsonValue>> Result;
    for (const auto& Key:Ordered) Result.Add(MakeShared<FJsonValueObject>(Combined.FindChecked(Key)));
    Object->SetArrayField(TEXT("consequence_scopes"),Result);
}
}

bool FOGCharacterWorldStateService::ReadIndividual(const FOGEntityId& EntityId,int64 WorldTick,
    FOGWorldIndividualView& Out,FString& OutError) const
{ return ReadIndividualAt(Store,EntityId,WorldTick,Out,OutError); }

bool FOGCharacterWorldStateService::ReadIndividualAt(const IOGWorldStore& Database,const FOGEntityId& Requested,
    int64 WorldTick,FOGWorldIndividualView& Out,FString& OutError)
{
    const FOGEntityId EntityId=Requested;
    Out={}; if (!CurrentTick(Database,WorldTick,OutError)) return false;
    bool Found=false; FString Json; int64 Revision=0;
    if (!Database.TryReadEntity(EntityId,Found,Out.EntityKind,Json,Revision,OutError)) return false;
    if (!Found || !CharacterKind(Out.EntityKind)) { OutError=TEXT("Individual state requires an existing canonical character."); return false; }
    TSharedPtr<FJsonObject> Entity,Life;
    if (!Read(Json,Entity,OutError) || !Load(Database,LifeKey(EntityId),TEXT("individual_lifecycle"),Found,Life,OutError)) return false;
    if (Entity->HasField(TEXT("diagnosticFixture"))) { OutError=TEXT("Diagnostic individuals do not supply production life state."); return false; }
    int64 Updated=0;
    if (!Integer(Life,TEXT("updated_world_tick"),Updated) || Updated>WorldTick)
    { OutError=TEXT("Individual projection cannot precede retained life history."); return false; }
    if (!OGContinuityAdmission::ReopenLatest(Database,EntityId,Updated,Life,OutError)) return false;
    Out.EntityId=EntityId; Out.LifeId=EntityId; Out.LifeState=TEXT("alive");
    Out.bUniqueWorldIndividual=Out.EntityKind==TEXT("npc");
    FString Text;
    if (Entity->TryGetStringField(TEXT("life_state"),Text)) Out.LifeState=FName(*Text);
    if (Life->TryGetStringField(TEXT("life_state"),Text)) Out.LifeState=FName(*Text);
    if (!Id(Entity,TEXT("combat_reward_life_id"),Out.LifeId,false)) return false;
    if (!Out.LifeId.IsValid()) Out.LifeId=EntityId;
    if (!Id(Life,TEXT("death_event_id"),Out.DeathEventId,false)) return false;
    if (Entity->TryGetStringField(TEXT("system_binding_id"),Text)) Out.SystemBindingId=FOGContentId(Text);
    if (Life->TryGetStringField(TEXT("origin_definition_id"),Text)) Out.OriginDefinitionId=FOGContentId(Text);
    if (Life->TryGetStringField(TEXT("simulation_tier_id"),Text)) Out.SimulationTierId=FOGContentId(Text);
    auto Conditions=Child(Life,TEXT("conditions")); bool Allowed=true;
    Conditions->TryGetBoolField(TEXT("available"),Allowed);
    Out.bAvailable=Out.LifeState==TEXT("alive") && Allowed && !Flag(Conditions,TEXT("incapacitated")) &&
        !Flag(Conditions,TEXT("captured")) && !Flag(Conditions,TEXT("missing"));
    FOGCharacterManifestationRecord Copy;
    if (!Database.TryReadCharacterManifestation(EntityId,Found,Copy,OutError)) return false;
    if ((Found && Copy.ManifestationId!=EntityId) || (!Found && Out.EntityKind==TEXT("character_manifestation")))
    { OutError=TEXT("Individual projection requires its exact retained Manifestation identity."); return false; }
    if (Found)
    {
        Out.ContractRulerId=Copy.OwningRulerId;
        Out.bAvailable&=Copy.IsLiveLifecycle() && Copy.AcquisitionWorldTick>=0 && Copy.AcquisitionWorldTick<=WorldTick;
    }
    else
    {
        TSharedPtr<FJsonObject> Contract;
        if (!Load(Database,ContractKey(EntityId),TEXT("individual_contract"),Found,Contract,OutError)) return false;
        int64 ContractTick=0;
        if (!Integer(Contract,TEXT("updated_world_tick"),ContractTick)) return false;
        if (Found && ContractTick<=WorldTick && Contract->TryGetStringField(TEXT("status"),Text) && Text==TEXT("active") &&
            !Id(Contract,TEXT("owner_id"),Out.ContractRulerId)) return false;
    }
    FOGNpcPromotionStateRecord Promotion;
    if (!Database.TryReadNpcPromotionState(EntityId,Found,Promotion,OutError)) return false;
    if (Found && Promotion.PromotedWorldTick<=WorldTick) { Out.bPromoted=true; Out.SimulationTierId=Promotion.SimulationTierId; }
    FOGWorldPresenceRecord Presence;
    if (!Database.TryReadWorldPresence(EntityId,Found,Presence,OutError)) return false;
    if (Found && Presence.UpdatedWorldTick<=WorldTick) Out.LocationId=Presence.LocationId;
    FOGStoredCombatVitality Vitality;
    if (!FOGCombatVitalityService::ReadStored(Database,EntityId,Found,Vitality,OutError)) return false;
    if (Found && Vitality.WorldTick<=WorldTick && Vitality.CurrentHp.GetSign()<=0) Out.bAvailable=false;
    Out.StateJson=Json; Out.LifecycleJson=Write(Life); return true;
}

bool FOGCharacterWorldStateService::BuildIndividualFacts(const FOGEntityId& EntityId,int64 WorldTick,
    TSharedPtr<FJsonObject>& Out,FString& OutError) const
{
    FOGWorldIndividualView View;
    if (!ReadIndividual(EntityId,WorldTick,View,OutError)) return false;
    Out=MakeShared<FJsonObject>(); TSharedPtr<FJsonObject> Life,State;
    if (!Read(View.LifecycleJson,Life,OutError) || !Read(View.StateJson,State,OutError)) return false;
    Life->SetStringField(TEXT("entity_id"),EntityId.ToString()); Life->SetStringField(TEXT("life_state"),View.LifeState.ToString());
    Life->SetStringField(TEXT("location_id"),View.LocationId.ToString()); Life->SetStringField(TEXT("contract_ruler_id"),View.ContractRulerId.ToString());
    Life->SetBoolField(TEXT("available"),View.bAvailable); Life->SetBoolField(TEXT("promoted"),View.bPromoted);
    Life->SetBoolField(TEXT("world_individual"),View.bUniqueWorldIndividual); Life->SetStringField(TEXT("simulation_tier_id"),View.SimulationTierId.ToString());
    Out->SetObjectField(TEXT("individual"),Life); Out->SetObjectField(TEXT("individual_state"),State); return true;
}

bool FOGCharacterWorldStateService::GenerateIndividual(const FOGEntityId& SourceEventId,int32 SourceOrdinal,
    int64 WorldTick,FOGEntityId& OutIndividual,FString& OutError,FOGOptionalPackageHost* Host)
{
    OutIndividual={}; FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    FOGWorldEvent Source; TSharedPtr<FJsonObject> SourceJson;
    if (!Event(Store,SourceEventId,WorldTick,Source,SourceJson,OutError)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Origins=nullptr;
    if (!SourceJson->TryGetArrayField(TEXT("individual_origins"),Origins) || !Origins->IsValidIndex(SourceOrdinal))
    { OutError=TEXT("This canonical event contains no requested individual origin."); return false; }
    auto Origin=(*Origins)[SourceOrdinal]->AsObject(); FOGEntityId Actor,Location; FString DefinitionText,SeedText,Movement;
    uint64 Seed=0;
    if (!Origin || !Id(Origin,TEXT("actor_id"),Actor) || !Id(Origin,TEXT("location_id"),Location) ||
        !Origin->TryGetStringField(TEXT("definition_id"),DefinitionText) || !Origin->TryGetStringField(TEXT("seed_exact"),SeedText) ||
        !LexTryParseString(Seed,*SeedText) || LexToString(Seed)!=SeedText || !Origin->TryGetStringField(TEXT("movement_context"),Movement))
    { OutError=TEXT("Individual origin requires exact authored composition, actor, physical location and persistent seed."); return false; }
    FOGEntityId Root;
    if (!RootCause(Store,Source,SourceJson,WorldTick,Root,OutError)) return false;
    Origin->SetStringField(TEXT("source_event_id"),SourceEventId.ToString()); Origin->SetStringField(TEXT("root_cause_event_id"),Root.ToString());
    const auto Request=StableId(TEXT("individual_origin_receipt"),SourceEventId.ToString()+TEXT(":")+LexToString(SourceOrdinal));
    const auto Individual=StableId(TEXT("world_individual"),Request.ToString()); bool Replayed=false;
    FOGWorldEvent PreviousOrigin;
    if (!Store.TryReadWorldEvent(Request,Replayed,PreviousOrigin,OutError)) return false;
    if (Replayed)
    {
        TSharedPtr<FJsonObject> Previous,Expected;
        if (PreviousOrigin.EventType!=TEXT("individual.generated") || PreviousOrigin.PrimaryEntity!=Individual ||
            PreviousOrigin.WorldTick>WorldTick || !Read(PreviousOrigin.PayloadJson,Previous,OutError) || !Read(Write(Origin),Expected,OutError)) return false;
        // These are retained execution evidence, not the authored origin operands.
        for (const TCHAR* Field:{TEXT("definition_provenance"),TEXT("source_event_id"),TEXT("root_cause_event_id")})
        { Previous->RemoveField(Field); Expected->RemoveField(Field); }
        if (Write(Previous)!=Write(Expected)) { OutError=TEXT("The individual origin receipt has different authored operands."); return false; }
        OutIndividual=Individual; return Transaction.Commit();
    }
    auto* Library=UOGDefinitionLibrary::Get(); auto* Definition=Library?Cast<UOGWorldIndividualOriginDefinition>(Library->Resolve(UOGWorldIndividualOriginDefinition::SystemId(),FOGContentId(DefinitionText))):nullptr;
    if (!Definition || !Definition->ValidateDefinition(OutError) || !Definition->AcceptedSourceEventTypes.Contains(Source.EventType))
    { if (OutError.IsEmpty()) OutError=TEXT("The individual origin has no installed causal generation rule."); return false; }
    bool Found=false; FOGLocationRecord Place;
    if (!Store.TryReadLocation(Location,Found,Place,OutError) || !Found || Place.CreatedWorldTick>WorldTick)
    { if (OutError.IsEmpty()) OutError=TEXT("Individual origin requires an existing physical Location."); return false; }
    FName ActorKind; FString ActorState; int64 ActorRevision=0;
    if (!Mentions(Source,Actor) || !Store.TryReadEntity(Actor,Found,ActorKind,ActorState,ActorRevision,OutError) || !Found)
    { if (OutError.IsEmpty()) OutError=TEXT("Individual origin must retain the actual actor of its canonical cause."); return false; }
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Provenance,OutError)) return false;
    FOGStrategicRuleContext Context; Context.ActorId=Actor; Context.SubjectId=Individual; Context.LocationId=Location; Context.TerritoryId=Place.TerritoryId;
    Context.WorldTick=WorldTick; Context.PackageHost=Host; Context.Facts=MakeShared<FJsonObject>(); Context.Facts->SetObjectField(TEXT("source_outcome"),SourceJson);
    auto Components=MakeShared<FJsonObject>(); auto Bindings=MakeShared<FJsonObject>();
    Context.Facts->SetObjectField(TEXT("generation"),Components); bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Definition->EligibilityJson,Context,Eligible,OutError)) return false;
    if (!Eligible) { OutError=TEXT("Canonical conditions do not support this individual generation."); return false; }
    FOGDeterministicRng Rng(Seed); FOGContentId BindingId=Definition->SystemBindingId;
    for (const auto& Slot:Definition->Slots)
    {
        TArray<const FOGIndividualGenerationChoice*> Choices; uint64 Total=0;
        for (const auto& Choice:Slot.Choices)
        {
            bool Fits=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Choice.EligibilityJson,Context,Fits,OutError)) return false;
            if (!Fits) continue;
            if (static_cast<uint64>(Choice.Weight)>MAX_uint64-Total) { OutError=TEXT("Individual choice weights exceed exact representation."); return false; }
            Total+=static_cast<uint64>(Choice.Weight); Choices.Add(&Choice);
        }
        if (Total==0) { OutError=TEXT("No authored modular choice is compatible with this individual's established components."); return false; }
        const uint64 Reject=(uint64(0)-Total)%Total; uint64 Draw=0;
        do { Draw=Rng.NextUInt64(); } while (Draw<Reject);
        uint64 Cursor=Draw%Total; const FOGIndividualGenerationChoice* Selected=nullptr;
        for (const auto* Choice:Choices)
        { if (Cursor<static_cast<uint64>(Choice->Weight)) { Selected=Choice; break; } Cursor-=static_cast<uint64>(Choice->Weight); }
        if (!Selected) return false;
        TSharedPtr<FJsonObject> ChoiceState; if (!Read(Selected->PropertiesJson,ChoiceState,OutError)) return false;
        ChoiceState->SetStringField(TEXT("choice_id"),Selected->ChoiceId.ToString());
        TArray<TSharedPtr<FJsonValue>> References;
        for (const auto& Ref:Selected->Components)
        {
            if (!Library->Resolve(Ref.System,Ref.Id)) { OutError=TEXT("A generated individual's authored component is unavailable."); return false; }
            auto R=MakeShared<FJsonObject>(); R->SetStringField(TEXT("system"),Ref.System.ToString()); R->SetStringField(TEXT("id"),Ref.Id.ToString());
            R->SetNumberField(TEXT("minimum_version"),Ref.MinimumVersion); References.Add(MakeShared<FJsonValueObject>(R));
        }
        ChoiceState->SetArrayField(TEXT("components"),References); Components->SetObjectField(Slot.Slot.ToString(),ChoiceState);
        for (const auto& Binding:Selected->ComponentBindings)
        {
            const FString Key=Binding.BindingSlot.ToString();
            if (Bindings->HasField(Key)) { OutError=TEXT("Selected individual components claim the same native binding slot."); return false; }
            auto Ref=MakeShared<FJsonObject>(); Ref->SetStringField(TEXT("system"),Binding.Definition.System.ToString());
            Ref->SetStringField(TEXT("id"),Binding.Definition.Id.ToString()); Ref->SetNumberField(TEXT("minimum_version"),Binding.Definition.MinimumVersion);
            Bindings->SetObjectField(Key,Ref);
        }
        if (Slot.Slot==Definition->CompositionSlot) BindingId=Selected->SystemBindingId;
    }
    auto* Composition=Cast<UOGSystemBindingDefinition>(Library->Resolve(TEXT("binding"),BindingId));
    if (!Composition || !Composition->ValidateDefinition(OutError)) { if (OutError.IsEmpty()) OutError=TEXT("The generated individual has no actual shared composition."); return false; }
    TSharedPtr<FJsonObject> State;
    if (!Read(Definition->InitialStateJson,State,OutError)) return false;
    if (State->HasField(TEXT("diagnosticFixture"))) { OutError=TEXT("Diagnostic origin state cannot create a production individual."); return false; }
    State->SetStringField(TEXT("individual_id"),Individual.ToString()); State->SetStringField(TEXT("system_binding_id"),BindingId.ToString());
    State->SetStringField(TEXT("origin_definition_id"),DefinitionText); State->SetStringField(TEXT("generation_seed_exact"),SeedText);
    State->SetStringField(TEXT("generation_rng_state_exact"),LexToString(Rng.GetState())); State->SetStringField(TEXT("generation_draws_exact"),LexToString(Rng.GetDrawCount()));
    State->SetObjectField(TEXT("generated_components"),Components); State->SetStringField(TEXT("life_state"),TEXT("alive"));
    State->SetObjectField(TEXT("system_binding_overrides"),Bindings);
    PutInteger(State,TEXT("born_world_tick"),WorldTick);
    if (!Store.UpsertEntity(Individual,TEXT("npc"),WorldTick,Write(State),OutError)) return false;
    TArray<FOGSystemBindingEntry> ActualBindings;
    if (!UOGSystemBindingComponent::ResolveCanonicalBindings(Store,Individual,Write(State),ActualBindings,OutError)) return false;
    FOGWorldPresenceRecord Presence; Presence.EntityId=Individual; Presence.LocationId=Location; Presence.MovementContext=FName(*Movement); Presence.UpdatedWorldTick=WorldTick;
    const TArray<TSharedPtr<FJsonValue>>* Position=nullptr;
    if (!Origin->TryGetArrayField(TEXT("position"),Position) || Position->Num()!=3)
    { OutError=TEXT("Individual origin requires its authored local physical position."); return false; }
    double P[3];
    for (int32 I=0;I<3;++I) if (!(*Position)[I]->TryGetNumber(P[I]) || !FMath::IsFinite(P[I])) return false;
    Presence.LocalPosition=FVector(P[0],P[1],P[2]);
    if (!FOGSharedWorldStateService(Store).UpdatePhysicalPresence(Presence,OutError)) return false;
    auto Life=MakeShared<FJsonObject>(); Life->SetStringField(TEXT("entity_id"),Individual.ToString()); Life->SetStringField(TEXT("life_state"),TEXT("alive"));
    Life->SetStringField(TEXT("origin_definition_id"),DefinitionText); Life->SetStringField(TEXT("simulation_tier_id"),Definition->InitialSimulationTierId.ToString());
    Life->SetObjectField(TEXT("provenance"),Provenance); PutInteger(Life,TEXT("updated_world_tick"),WorldTick);
    AppendBiography(Life,Request,SourceEventId,Definition->DefinitionId,WorldTick,Origin);
    if (!Save(Store,LifeKey(Individual),TEXT("individual_lifecycle"),WorldTick,Life,OutError)) return false;
    Origin->SetObjectField(TEXT("definition_provenance"),Provenance);
    if (!Emit(Store,Request,TEXT("individual.generated"),Individual,WorldTick,Origin,{SourceEventId,Actor,Location,Root},OutError)) return false;
    OutIndividual=Individual; return Transaction.Commit();
}

bool FOGCharacterWorldStateService::ApplyIndividualRule(const FOGEntityId& EntityId,const FOGContentId& RuleId,
    const FOGEntityId& SourceEventId,const FOGEntityId& RequestId,int64 WorldTick,const FOGWorldStrategicEffectExecutor& Execute,
    bool& bOutApplied,FString& OutError,FOGOptionalPackageHost* Host)
{
    return ApplyIndividualRuleInternal(EntityId,RuleId,SourceEventId,RequestId,WorldTick,Execute,bOutApplied,OutError,Host,{});
}

bool FOGCharacterWorldStateService::ApplyIndividualRuleInternal(const FOGEntityId& EntityId,const FOGContentId& RuleId,
    const FOGEntityId& SourceEventId,const FOGEntityId& RequestId,int64 WorldTick,const FOGWorldStrategicEffectExecutor& Execute,
    bool& bOutApplied,FString& OutError,FOGOptionalPackageHost* Host,const FOGEntityId& CausalActionId)
{
    bOutApplied=false; FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    auto Request=MakeShared<FJsonObject>(); Request->SetStringField(TEXT("entity_id"),EntityId.ToString());
    Request->SetStringField(TEXT("rule_id"),RuleId.ToString()); Request->SetStringField(TEXT("source_event_id"),SourceEventId.ToString());
    bool Found=false; FOGWorldEvent Existing;
    if (!Store.TryReadWorldEvent(RequestId,Found,Existing,OutError)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> Prior; FString Rule,Source;
        const bool LifeReceipt=Existing.EventType==TEXT("individual.promoted") || Existing.EventType==TEXT("individual.state_changed") ||
            Existing.EventType==TEXT("individual.died") || Existing.EventType==TEXT("individual.revived") ||
            Existing.EventType==TEXT("individual.existentially_destroyed") || Existing.EventType==TEXT("individual.regressed") ||
            Existing.EventType==TEXT("individual.reincarnated") || Existing.EventType==TEXT("individual.terminated") ||
            Existing.EventType==TEXT("individual.recruited") || Existing.EventType==TEXT("individual.released") || Existing.EventType==TEXT("individual.heroified");
        if (!LifeReceipt || Existing.EventId!=RequestId || Existing.PrimaryEntity!=EntityId || Existing.WorldTick>WorldTick || !Read(Existing.PayloadJson,Prior,OutError) ||
            !Prior->TryGetStringField(TEXT("rule_id"),Rule) || Rule!=RuleId.ToString() ||
            !Prior->TryGetStringField(TEXT("source_event_id"),Source) || Source!=SourceEventId.ToString())
        { OutError=TEXT("Individual rule request identity was used for another consequence."); return false; }
        if (!OGContinuityAdmission::Verify(Store,Existing,Prior,OutError)) return false;
        bOutApplied=true; return Transaction.Commit();
    }
    FOGWorldEvent Source; TSharedPtr<FJsonObject> SourceJson;
    if (!Event(Store,SourceEventId,WorldTick,Source,SourceJson,OutError)) return false;
    auto* Library=UOGDefinitionLibrary::Get(); auto* Rule=Library?Cast<UOGIndividualLifecycleRuleDefinition>(Library->Resolve(UOGIndividualLifecycleRuleDefinition::SystemId(),RuleId)):nullptr;
    if (!Rule || !Rule->ValidateDefinition(OutError) || !Rule->AcceptedSourceEventTypes.Contains(Source.EventType))
    { if (OutError.IsEmpty()) OutError=TEXT("Individual consequence lacks its exact installed source-event rule."); return false; }
    if (CausalActionId.IsValid())
    {
        FOGWorldEvent Action; TSharedPtr<FJsonObject> ActionPayload; FOGEntityId Parent;
        if (!Event(Store,CausalActionId,WorldTick,Action,ActionPayload,OutError) || Action.EventType!=TEXT("individual.followup_due") ||
            Action.PrimaryEntity!=EntityId || !Id(ActionPayload,TEXT("source_event_id"),Parent) || Parent!=SourceEventId)
        { if (OutError.IsEmpty()) OutError=TEXT("Individual followup requires its actual scheduled causal action."); return false; }
    }
    FCausalRule Causal;
    if (!CausalRule(Store,Source,SourceJson,Rule->System,RuleId,EntityId,WorldTick,CausalActionId,Causal,OutError)) return false;
    if (Causal.Found)
    {
        FString Status; Causal.State->TryGetStringField(TEXT("status"),Status);
        if (Status==TEXT("applied") && Causal.State->HasField(TEXT("continuity_activation_event_id")))
        {
            FOGEntityId Activation,Receipt,Root; FOGWorldEvent Previous; TSharedPtr<FJsonObject> PreviousPayload;
            if (!Id(Causal.State,TEXT("continuity_activation_event_id"),Activation) ||
                !Id(Causal.State,TEXT("receipt_id"),Receipt) || Receipt!=Activation ||
                !Event(Store,Activation,WorldTick,Previous,PreviousPayload,OutError) ||
                Previous.EventId!=Activation || Previous.PrimaryEntity!=EntityId ||
                !Id(PreviousPayload,TEXT("root_cause_event_id"),Root) || Root!=Causal.Root ||
                !PreviousPayload->HasField(TEXT("continuity_activation_schema")) ||
                !OGContinuityAdmission::Verify(Store,Previous,PreviousPayload,OutError))
            { if (OutError.IsEmpty()) OutError=TEXT("The retained intervention lost its original causal application."); return false; }
        }
        bOutApplied=Status==TEXT("applied"); return Transaction.Commit();
    }
    FOGWorldIndividualView Before;
    FOGStrategicRuleContext Context; bool Eligible=false;
    if (!LifeContext(Store,*Rule,EntityId,Source,SourceJson,WorldTick,Before,Context,Eligible,OutError,Host,CausalActionId)) return false;
    if (!Eligible) return Transaction.Commit();
    bool Affordable=false; TArray<TSharedPtr<FJsonValue>> SelectedCosts;
    if (!CanPay(Store,Context.ActorId,Rule->Costs,WorldTick,Affordable,SelectedCosts,OutError)) return false;
    if (!Affordable) return Transaction.Commit();
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,OutError)) return false;
    if (!MarkCausalRule(Store,Causal,TEXT("resolving"),RequestId,WorldTick,OutError)) return false;
    Request->SetStringField(TEXT("root_cause_event_id"),Causal.Root.ToString());
    TSharedPtr<FJsonObject> Entity,Life;
    if (!Read(Before.StateJson,Entity,OutError) || !Read(Before.LifecycleJson,Life,OutError)) return false;
    auto Conditions=Child(Life,TEXT("conditions"));
    TSharedPtr<FJsonObject> PendingContract; FOGEntityId PendingHeroicRecord;
    const bool NewIncarnation=Rule->Transition==EOGIndividualLifeTransition::Regress || Rule->Transition==EOGIndividualLifeTransition::Reincarnate;
    const bool Restoring=Rule->Transition==EOGIndividualLifeTransition::Recover ||
        Rule->Transition==EOGIndividualLifeTransition::Resurrect || NewIncarnation;
    bool HadVitality=false; FOGStoredCombatVitality PriorVitality;
    if (Restoring && !FOGCombatVitalityService(Store).Read(EntityId,HadVitality,PriorVitality,OutError)) return false;
    FOGEntityId PreviousIncarnation,NextIncarnation;
    if (!Id(Life,TEXT("incarnation_id"),PreviousIncarnation,false)) return false;
    if (!PreviousIncarnation.IsValid()) PreviousIncarnation=EntityId;
    if (NewIncarnation)
    {
        NextIncarnation=StableId(TEXT("individual_incarnation"),RequestId.ToString());
        Request->SetStringField(TEXT("incarnation_before"),PreviousIncarnation.ToString());
        Request->SetStringField(TEXT("incarnation_after"),NextIncarnation.ToString());
        Request->SetStringField(TEXT("continuity_route_id"),Rule->ContinuityRouteId.ToString());
        auto Archive=MakeShared<FJsonObject>(); Archive->SetStringField(TEXT("entity_id"),EntityId.ToString());
        Archive->SetStringField(TEXT("incarnation_id"),PreviousIncarnation.ToString()); Archive->SetStringField(TEXT("next_incarnation_id"),NextIncarnation.ToString());
        Archive->SetStringField(TEXT("transition_receipt_id"),RequestId.ToString()); Archive->SetStringField(TEXT("source_event_id"),SourceEventId.ToString());
        Archive->SetStringField(TEXT("entity_state_json"),Before.StateJson); Archive->SetStringField(TEXT("lifecycle_json"),Before.LifecycleJson);
        PutInteger(Archive,TEXT("ended_world_tick"),WorldTick); Archive->SetObjectField(TEXT("qualified_inheritance"),Context.Evidence);
        const auto ArchiveId=StableId(TEXT("individual_incarnation_history"),EntityId.ToString()+TEXT(":")+PreviousIncarnation.ToString());
        TSharedPtr<FJsonObject> ExistingArchive;
        if (!Load(Store,ArchiveId,TEXT("individual_incarnation_history"),Found,ExistingArchive,OutError)) return false;
        if (Found) { OutError=TEXT("The previous incarnation already has an immutable continuation history."); return false; }
        if (!Save(Store,ArchiveId,TEXT("individual_incarnation_history"),WorldTick,Archive,OutError)) return false;
    }
    switch (Rule->Transition)
    {
    case EOGIndividualLifeTransition::Promote:
        Life->SetStringField(TEXT("simulation_tier_id"),Rule->SimulationTierId.ToString()); Life->SetBoolField(TEXT("named_individual"),true);
        if (Rule->SystemBindingId.IsValid()) Entity->SetStringField(TEXT("system_binding_id"),Rule->SystemBindingId.ToString());
        break;
    case EOGIndividualLifeTransition::Incapacitate: Conditions->SetBoolField(TEXT("incapacitated"),true); break;
    case EOGIndividualLifeTransition::Capture:
        Conditions->SetBoolField(TEXT("captured"),true); Conditions->SetStringField(TEXT("captor_id"),Context.ActorId.ToString()); break;
    case EOGIndividualLifeTransition::Missing: Conditions->SetBoolField(TEXT("missing"),true); break;
    case EOGIndividualLifeTransition::Die:
        Life->SetStringField(TEXT("life_state"),TEXT("dead")); Life->SetStringField(TEXT("death_event_id"),RequestId.ToString());
        PutInteger(Life,TEXT("died_world_tick"),WorldTick); Entity->SetStringField(TEXT("life_state"),TEXT("dead"));
        break;
    case EOGIndividualLifeTransition::ExistentialDestroy:
        Life->SetStringField(TEXT("life_state"),TEXT("existentially_destroyed"));
        Life->SetStringField(TEXT("destruction_event_id"),RequestId.ToString()); PutInteger(Life,TEXT("destroyed_world_tick"),WorldTick);
        Entity->SetStringField(TEXT("life_state"),TEXT("existentially_destroyed")); break;
    case EOGIndividualLifeTransition::Terminate:
        Life->SetStringField(TEXT("life_state"),TEXT("terminal")); Life->SetStringField(TEXT("terminal_event_id"),RequestId.ToString());
        PutInteger(Life,TEXT("terminated_world_tick"),WorldTick); Entity->SetStringField(TEXT("life_state"),TEXT("terminal")); break;
    case EOGIndividualLifeTransition::Regress:
    case EOGIndividualLifeTransition::Reincarnate:
        Life->SetStringField(TEXT("life_state"),TEXT("alive")); Life->SetStringField(TEXT("incarnation_id"),NextIncarnation.ToString());
        Entity->SetStringField(TEXT("life_state"),TEXT("alive")); PutInteger(Life,TEXT("incarnated_world_tick"),WorldTick); break;
    case EOGIndividualLifeTransition::Resurrect:
    case EOGIndividualLifeTransition::Recover:
    {
        if (Rule->Transition==EOGIndividualLifeTransition::Resurrect)
        { Life->SetStringField(TEXT("life_state"),TEXT("alive")); Entity->SetStringField(TEXT("life_state"),TEXT("alive")); PutInteger(Life,TEXT("revived_world_tick"),WorldTick); }
        break;
    }
    case EOGIndividualLifeTransition::Recruit:
    case EOGIndividualLifeTransition::Release:
    {
        if (!Before.bUniqueWorldIndividual)
        { OutError=TEXT("World recruitment does not rewrite a Manifestation's independent acquisition contract."); return false; }
        TSharedPtr<FJsonObject> Contract;
        if (!Load(Store,ContractKey(EntityId),TEXT("individual_contract"),Found,Contract,OutError)) return false;
        FString Status; Contract->TryGetStringField(TEXT("status"),Status);
        if (Rule->Transition==EOGIndividualLifeTransition::Recruit && Status==TEXT("active") && Before.ContractRulerId!=Context.ActorId)
        { OutError=TEXT("Recruitment cannot silently replace an existing unique individual's contract."); return false; }
        if (Rule->Transition==EOGIndividualLifeTransition::Release && (!Found || Before.ContractRulerId!=Context.ActorId))
        { OutError=TEXT("Release requires the actual existing world-individual contract owner."); return false; }
        Contract->SetStringField(TEXT("entity_id"),EntityId.ToString()); Contract->SetStringField(TEXT("owner_id"),Context.ActorId.ToString());
        Contract->SetStringField(TEXT("status"),Rule->Transition==EOGIndividualLifeTransition::Recruit?TEXT("active"):TEXT("released"));
        Contract->SetStringField(TEXT("source_event_id"),SourceEventId.ToString()); Contract->SetStringField(TEXT("receipt_id"),RequestId.ToString());
        PutInteger(Contract,TEXT("updated_world_tick"),WorldTick); Contract->SetObjectField(TEXT("provenance"),Provenance);
        PendingContract=Contract;
        Request->SetStringField(TEXT("contract_ruler_id"),Context.ActorId.ToString());
        break;
    }
    case EOGIndividualLifeTransition::Heroify:
    {
        FOGWorldEvent Death; TSharedPtr<FJsonObject> DeathPayload;
        if (!Event(Store,Before.DeathEventId,WorldTick,Death,DeathPayload,OutError) || Death.EventType!=TEXT("individual.died") || Death.PrimaryEntity!=EntityId)
        { if (OutError.IsEmpty()) OutError=TEXT("Heroification requires this individual's actual canonical death."); return false; }
        TArray<FOGHeroicRecord> ExistingRecords;
        if (!Store.ListHeroicRecordsByIdentity(Rule->HeroicIdentityId,ExistingRecords,OutError)) return false;
        FOGEntityId RecordId;
        for (const auto& Record:ExistingRecords)
            if (Record.SourceWorldEntityId==EntityId && Record.DeathEventId==Before.DeathEventId && Record.PatternId==Rule->HeroicPatternId) RecordId=Record.RecordId;
        if (!RecordId.IsValid()) RecordId=StableId(TEXT("heroic_record"),EntityId.ToString()+TEXT(":")+Before.DeathEventId.ToString()+
            TEXT(":")+Rule->HeroicIdentityId.ToString()+TEXT(":")+Rule->HeroicPatternId.ToString());
        PendingHeroicRecord=RecordId;
        Request->SetStringField(TEXT("heroic_record_id"),RecordId.ToString()); Life->SetStringField(TEXT("heroic_record_id"),RecordId.ToString());
        Request->SetStringField(TEXT("heroic_access_state"),Rule->HeroicAccessState.ToString());
        break;
    }
    default: break;
    }
    TSharedPtr<FJsonObject> Changes,Biography;
    if (!Read(Rule->ConditionChangesJson,Changes,OutError) || !Read(Rule->BiographyFactJson,Biography,OutError)) return false;
    for (const auto& Pair:Changes->Values) Conditions->SetField(Pair.Key,Pair.Value);
    Life->SetStringField(TEXT("entity_id"),EntityId.ToString());
    if (!Life->HasField(TEXT("life_state"))) Life->SetStringField(TEXT("life_state"),Before.LifeState.ToString());
    PutInteger(Life,TEXT("updated_world_tick"),WorldTick); Life->SetObjectField(TEXT("provenance"),Provenance);
    Request->SetStringField(TEXT("before_life_state"),Before.LifeState.ToString()); Request->SetStringField(TEXT("after_life_state"),Life->GetStringField(TEXT("life_state")));
    Request->SetStringField(TEXT("actor_id"),Context.ActorId.ToString()); Request->SetObjectField(TEXT("definition_provenance"),Provenance);
    Request->SetObjectField(TEXT("biography_fact"),Biography); Request->SetStringField(TEXT("summary"),Rule->ReportSummary.ToString());
    Request->SetArrayField(TEXT("consumed_resources"),SelectedCosts); Request->SetObjectField(TEXT("world_state_inputs"),Context.Evidence);
    TArray<FOGEntityId> Related={SourceEventId,Context.ActorId,Before.LocationId,Before.ContractRulerId,Causal.Root};
    if (!OGContinuityAdmission::Project(*Rule,Before,Context,Request,&Related,OutError) ||
        !ReceiptEffects(Rule->Effects,Context,Request,OutError) ||
        !Emit(Store,RequestId,LifeEvent(Rule->Transition),EntityId,WorldTick,Request,Related,OutError)) return false;
    bool EffectsApplied=false; FString FailureReason;
    if (!ExecuteEffects(Rule->Effects,Execute,Context,RequestId,EffectsApplied,FailureReason,OutError)) return false;
    if (!EffectsApplied) return Blocked(Store,Transaction,TEXT("individual.rule_blocked"),EntityId,SourceEventId,RuleId,RequestId,
        WorldTick,FailureReason,Before.ContractRulerId,Causal,OutError);
    if (!Spend(Store,Context.ActorId,Rule->Costs,WorldTick,OutError)) return false;
    if (Rule->Transition==EOGIndividualLifeTransition::Promote &&
        !PromoteNpc(EntityId,Rule->SimulationTierId,WorldTick,SourceEventId,Rule->PresentationPackageStateJson,OutError)) return false;
    if (PendingContract)
    {
        FOGWorldIndividualView Current;
        if (!ReadIndividual(EntityId,WorldTick,Current,OutError)) return false;
        if ((Rule->Transition==EOGIndividualLifeTransition::Recruit && Current.ContractRulerId.IsValid() && Current.ContractRulerId!=Context.ActorId) ||
            (Rule->Transition==EOGIndividualLifeTransition::Release && Current.ContractRulerId!=Context.ActorId))
        { OutError=TEXT("The actual contract changed during this individual's authored effects."); return false; }
        if (!Save(Store,ContractKey(EntityId),TEXT("individual_contract"),WorldTick,PendingContract,OutError)) return false;
    }
    if (PendingHeroicRecord.IsValid())
    {
        FOGEntityId RecordId;
        if (!CreateHeroicRecord(EntityId,Rule->HeroicIdentityId,Before.DeathEventId,Rule->HeroicPatternId,WorldTick,RecordId,OutError)) return false;
        if (RecordId!=PendingHeroicRecord) { OutError=TEXT("Heroic recording lost its exact original-life identity."); return false; }
        FOGHeroicRecord Record; TSharedPtr<FJsonObject> RecordState;
        if (!Store.TryReadHeroicRecord(RecordId,Found,Record,OutError) || !Found || !Read(Record.StateJson,RecordState,OutError)) return false;
        Record.GachaAccessState=Rule->HeroicAccessState; RecordState->SetObjectField(TEXT("provenance"),Provenance);
        RecordState->SetStringField(TEXT("heroification_receipt_id"),RequestId.ToString());
        RecordState->SetStringField(TEXT("source_world_individual_id"),EntityId.ToString()); Record.StateJson=Write(RecordState);
        if (!Store.UpsertHeroicRecord(Record,Record.CreatedWorldTick,OutError)) return false;
    }
    if (Restoring)
    {
        FOGStoredCombatVitality Vitality; bool HasVitality=false;
        if (!FOGCombatVitalityService(Store).Read(EntityId,HasVitality,Vitality,OutError)) return false;
        if ((HadVitality && !HasVitality) || (HasVitality && (Vitality.WorldTick>WorldTick ||
            Vitality.CurrentHp.GetSign()<=0 || (!NewIncarnation && Vitality.LifeId!=Before.LifeId))))
        { OutError=TEXT("Availability recovery requires actual authored restoration of the retained native vitality."); return false; }
        if (HadVitality && (PriorVitality.CurrentHp.IsZero() || Vitality.LifeId!=PriorVitality.LifeId))
        {
            // Neither dropping retained HP nor changing the reward epoch
            // simulates healing. Even a new life needs an actual successor.
            bool Comparable=false,Earlier=false;
            if (Vitality.WorldTick!=WorldTick || PriorVitality.ReceiptId==Vitality.ReceiptId ||
                !Store.WasEventAppendedBefore(RequestId,Vitality.ReceiptId,Comparable,Earlier,OutError) ||
                !Comparable || !Earlier)
            { if (OutError.IsEmpty()) OutError=TEXT("The continuation did not produce its required health outcome."); return false; }
        }
    }
    if (Rule->Transition==EOGIndividualLifeTransition::Terminate)
    {
        FOGWorldIndividualView Current; auto Recheck=Context; bool StillTerminal=false;
        Recheck.Evidence=MakeShared<FJsonObject>();
        if (!ReadIndividual(EntityId,WorldTick,Current,OutError) || !BuildIndividualFacts(EntityId,WorldTick,Recheck.Facts,OutError)) return false;
        Recheck.Facts->SetObjectField(TEXT("source_outcome"),SourceJson);
        if (!FOGExistentialContinuityService(Store).Qualify(*Rule,Current,Recheck,StillTerminal,OutError)) return false;
        if (!StillTerminal) { OutError=TEXT("A legitimate continuation remains after the proposed terminal consequences."); return false; }
    }
    // Shared effects may have changed this same individual's retained state.
    // Publish only this transition's own changes onto that actual new state.
    TSharedPtr<FJsonObject> CurrentLife;
    if (!Load(Store,LifeKey(EntityId),TEXT("individual_lifecycle"),Found,CurrentLife,OutError)) return false;
    if (Request->HasField(TEXT("continuity_activation_schema")))
    {
        FOGEntityId StillCurrent; FString State;
        if (!Id(CurrentLife,TEXT("incarnation_id"),StillCurrent,CurrentLife->HasField(TEXT("incarnation_id"))) ||
            (StillCurrent.IsValid()?StillCurrent:EntityId)!=PreviousIncarnation ||
            (CurrentLife->HasField(TEXT("life_state")) &&
             (!CurrentLife->TryGetStringField(TEXT("life_state"),State) || FName(*State)!=Before.LifeState)))
        { OutError=TEXT("Another life transition intervened during the compound consequence."); return false; }
        CurrentLife->SetStringField(TEXT("continuity_activation_event_id"),RequestId.ToString());
        Causal.State->SetStringField(TEXT("continuity_activation_event_id"),RequestId.ToString());
    }
    auto CurrentConditions=Child(CurrentLife,TEXT("conditions"));
    for (const auto& Pair:Changes->Values) CurrentConditions->SetField(Pair.Key,Pair.Value);
    if (Rule->Transition==EOGIndividualLifeTransition::Incapacitate) CurrentConditions->SetBoolField(TEXT("incapacitated"),true);
    if (Rule->Transition==EOGIndividualLifeTransition::Capture)
    { CurrentConditions->SetBoolField(TEXT("captured"),true); CurrentConditions->SetStringField(TEXT("captor_id"),Context.ActorId.ToString()); }
    if (Rule->Transition==EOGIndividualLifeTransition::Missing) CurrentConditions->SetBoolField(TEXT("missing"),true);
    if (!CurrentLife->HasField(TEXT("life_state"))) CurrentLife->SetStringField(TEXT("life_state"),Before.LifeState.ToString());
    if (Rule->Transition==EOGIndividualLifeTransition::Die)
    {
        CurrentLife->SetStringField(TEXT("life_state"),TEXT("dead")); CurrentLife->SetStringField(TEXT("death_event_id"),RequestId.ToString());
        PutInteger(CurrentLife,TEXT("died_world_tick"),WorldTick);
    }
    if (Rule->Transition==EOGIndividualLifeTransition::Resurrect)
    { CurrentLife->SetStringField(TEXT("life_state"),TEXT("alive")); PutInteger(CurrentLife,TEXT("revived_world_tick"),WorldTick); }
    if (Rule->Transition==EOGIndividualLifeTransition::ExistentialDestroy)
    {
        CurrentLife->SetStringField(TEXT("life_state"),TEXT("existentially_destroyed"));
        CurrentLife->SetStringField(TEXT("destruction_event_id"),RequestId.ToString()); PutInteger(CurrentLife,TEXT("destroyed_world_tick"),WorldTick);
    }
    if (Rule->Transition==EOGIndividualLifeTransition::Terminate)
    {
        CurrentLife->SetStringField(TEXT("life_state"),TEXT("terminal")); CurrentLife->SetStringField(TEXT("terminal_event_id"),RequestId.ToString());
        PutInteger(CurrentLife,TEXT("terminated_world_tick"),WorldTick);
    }
    if (NewIncarnation)
    {
        CurrentLife->SetStringField(TEXT("life_state"),TEXT("alive")); CurrentLife->SetStringField(TEXT("incarnation_id"),NextIncarnation.ToString());
        CurrentLife->SetStringField(TEXT("previous_incarnation_id"),PreviousIncarnation.ToString());
        CurrentLife->SetStringField(TEXT("incarnation_transition_receipt"),RequestId.ToString()); PutInteger(CurrentLife,TEXT("incarnated_world_tick"),WorldTick);
    }
    if (Rule->ContinuityLaw.Id.IsValid()) CurrentLife->SetStringField(TEXT("continuity_law_id"),Rule->ContinuityLaw.Id.ToString());
    if (Rule->Transition==EOGIndividualLifeTransition::Promote)
    { CurrentLife->SetStringField(TEXT("simulation_tier_id"),Rule->SimulationTierId.ToString()); CurrentLife->SetBoolField(TEXT("named_individual"),true); }
    if (PendingHeroicRecord.IsValid()) CurrentLife->SetStringField(TEXT("heroic_record_id"),PendingHeroicRecord.ToString());
    CurrentLife->SetStringField(TEXT("entity_id"),EntityId.ToString()); PutInteger(CurrentLife,TEXT("updated_world_tick"),WorldTick);
    CurrentLife->SetObjectField(TEXT("provenance"),Provenance); AppendBiography(CurrentLife,RequestId,SourceEventId,RuleId,WorldTick,Biography);
    Life=CurrentLife; Conditions=CurrentConditions;
    FName EntityKind; FString CurrentState; int64 Revision=0;
    if (!Store.TryReadEntity(EntityId,Found,EntityKind,CurrentState,Revision,OutError) || !Found ||
        !Read(CurrentState,Entity,OutError)) return false;
    Entity->SetStringField(TEXT("life_state"),Life->GetStringField(TEXT("life_state")));
    if (Rule->Transition==EOGIndividualLifeTransition::Promote && Rule->SystemBindingId.IsValid())
        Entity->SetStringField(TEXT("system_binding_id"),Rule->SystemBindingId.ToString());
    Entity->SetObjectField(TEXT("individual_availability"),Conditions);
    if (!OGContinuityAdmission::ReopenLatest(Store,EntityId,WorldTick,Life,OutError) ||
        !Store.UpsertEntity(EntityId,Before.EntityKind,WorldTick,Write(Entity),OutError) ||
        !Save(Store,LifeKey(EntityId),TEXT("individual_lifecycle"),WorldTick,Life,OutError)) return false;
    if (Rule->FollowupRuleId.IsValid())
    {
        auto* Followup=Cast<UOGIndividualLifecycleRuleDefinition>(Library->Resolve(UOGIndividualLifecycleRuleDefinition::SystemId(),Rule->FollowupRuleId));
        if (!Followup || !Followup->ValidateDefinition(OutError)) { if (OutError.IsEmpty()) OutError=TEXT("The actual individual followup rule is unavailable."); return false; }
        int64 Due=0; if (!LocalDeadline(Store,Before.LocationId,WorldTick,Rule->FollowupDelayLocalTicks,Due,OutError)) return false;
        auto Pending=MakeShared<FJsonObject>(); Pending->SetStringField(TEXT("entity_id"),EntityId.ToString());
        Pending->SetStringField(TEXT("owner_id"),Before.ContractRulerId.IsValid()?Before.ContractRulerId.ToString():EntityId.ToString());
        Pending->SetStringField(TEXT("pending_rule_id"),Rule->FollowupRuleId.ToString()); Pending->SetStringField(TEXT("source_event_id"),RequestId.ToString());
        Pending->SetStringField(TEXT("location_id"),Before.LocationId.ToString()); Pending->SetStringField(TEXT("status"),TEXT("pending"));
        PutInteger(Pending,TEXT("next_due_tick"),Due); PutInteger(Pending,TEXT("updated_world_tick"),WorldTick);
        PutInteger(Pending,TEXT("started_world_tick"),WorldTick); PutInteger(Pending,TEXT("delay_local_ticks"),Rule->FollowupDelayLocalTicks);
        Pending->SetNumberField(TEXT("requested_loss_bps"),Followup->RequestedIrreversibleLossBps); Pending->SetNumberField(TEXT("maximum_loss_bps"),Followup->MaximumOfflineLossBps);
        Pending->SetBoolField(TEXT("protected_collapse"),Followup->bProtectedCatastrophicCollapse); bool Locked=false;
        auto CauseContext=Context; CauseContext.Evidence=MakeShared<FJsonObject>();
        if (!FOGStrategicRuleExecution::Evaluate(Store,Followup->CausallyLockedPredicateJson,CauseContext,Locked,OutError)) return false;
        Locked&=!CauseContext.Evidence->Values.IsEmpty() && !FOGStrategicRuleExecution::IsOfflineResolution(Store);
        Pending->SetBoolField(TEXT("causally_locked"),Locked);
        if (Locked) { PutInteger(Pending,TEXT("causally_locked_at"),WorldTick); Pending->SetObjectField(TEXT("causal_evidence"),CauseContext.Evidence); }
        TSharedPtr<FJsonObject> FollowupProvenance;
        if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Followup,Host,FollowupProvenance,OutError)) return false;
        Pending->SetObjectField(TEXT("provenance"),FollowupProvenance);
        if (!Save(Store,StableId(TEXT("individual_transition"),RequestId.ToString()),TEXT("individual_transition"),WorldTick,Pending,OutError)) return false;
    }
    FString Summary=Rule->ReportSummary.ToString(); bool Urgent=false;
    switch (Rule->Transition)
    {
    case EOGIndividualLifeTransition::Die: Urgent=true; if (Summary.IsEmpty()) Summary=TEXT("An individual under your Authority has died."); break;
    case EOGIndividualLifeTransition::Resurrect: Urgent=true; if (Summary.IsEmpty()) Summary=TEXT("An individual's original World life has been restored through its resolved recovery mechanism."); break;
    case EOGIndividualLifeTransition::ExistentialDestroy: Urgent=true; if (Summary.IsEmpty()) Summary=TEXT("An individual is unavailable after an exceptional destructive consequence. Legitimate continuations are being evaluated."); break;
    case EOGIndividualLifeTransition::Regress: Urgent=true; if (Summary.IsEmpty()) Summary=TEXT("An individual continues through Regression. Earlier history and its consequences remain."); break;
    case EOGIndividualLifeTransition::Reincarnate: Urgent=true; if (Summary.IsEmpty()) Summary=TEXT("An individual continues in a new incarnation through a resolved recovery mechanism."); break;
    case EOGIndividualLifeTransition::Terminate: Urgent=true; if (Summary.IsEmpty()) Summary=TEXT("An individual's history has reached its terminal conclusion without a remaining continuation."); break;
    case EOGIndividualLifeTransition::Recover: Urgent=true; if (Summary.IsEmpty()) Summary=TEXT("An individual's authored recovery has resolved."); break;
    case EOGIndividualLifeTransition::Capture: Urgent=true; if (Summary.IsEmpty()) Summary=TEXT("An individual under your Authority has been captured."); break;
    case EOGIndividualLifeTransition::Missing: Urgent=true; if (Summary.IsEmpty()) Summary=TEXT("An individual under your Authority is missing."); break;
    default: break;
    }
    if (!Summary.IsEmpty())
    {
        TArray<FOGEntityId> Owners;
        if (Before.ContractRulerId.IsValid()) Owners.Add(Before.ContractRulerId);
        if (Rule->Transition==EOGIndividualLifeTransition::Recruit) Owners.AddUnique(Context.ActorId);
        FOGRulerSovereigntyStateRecord Sovereignty; bool HasSovereignty=false;
        if (!Store.TryReadRulerSovereigntyState(EntityId,HasSovereignty,Sovereignty,OutError)) return false;
        if (Before.EntityKind==TEXT("ruler") || HasSovereignty) Owners.AddUnique(EntityId);
        auto ReportPayload=MakeShared<FJsonObject>(); ReportPayload->SetStringField(TEXT("summary"),Summary);
        ReportPayload->SetStringField(TEXT("individual_id"),EntityId.ToString()); ReportPayload->SetStringField(TEXT("source_receipt_id"),RequestId.ToString());
        ReportPayload->SetStringField(TEXT("life_state"),Life->GetStringField(TEXT("life_state")));
        for (const auto& Owner:Owners)
        {
            FOGEntityId Report;
            if (!FOGReportService(Store).CreateReport(Owner,RequestId,TEXT("individual"),Urgent?FOGReportService::UrgentPriority:0,WorldTick,Write(ReportPayload),Report,OutError)) return false;
        }
    }
    if (!MarkCausalRule(Store,Causal,TEXT("applied"),RequestId,WorldTick,OutError)) return false;
    bOutApplied=true; return Transaction.Commit();
}

bool FOGCharacterWorldStateService::ReadRelationship(const FOGEntityId& First,const FOGEntityId& Second,
    const FOGContentId& TypeId,bool bSymmetric,int64 WorldTick,bool& bOutFound,FString& OutStateJson,FString& OutError) const
{
    bOutFound=false; OutStateJson=TEXT("{}"); TSharedPtr<FJsonObject> State;
    if (!First.IsValid() || !Second.IsValid() || First==Second) return true;
    FOGEntityId Key;
    if (!LoadRelationship(Store,First,Second,TypeId,bSymmetric,WorldTick,Key,bOutFound,State,OutError)) return false;
    OutStateJson=Write(State); return true;
}

bool FOGCharacterWorldStateService::ApplyRelationshipRule(const FOGContentId& RuleId,const FOGEntityId& SourceEventId,
    const FOGEntityId& RequestId,int64 WorldTick,const FOGWorldStrategicEffectExecutor& Execute,
    bool& bOutApplied,FString& OutError,FOGOptionalPackageHost* Host)
{
    bOutApplied=false; FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    FOGWorldEvent Source; TSharedPtr<FJsonObject> SourceJson;
    if (!Event(Store,SourceEventId,WorldTick,Source,SourceJson,OutError)) return false;
    auto* Library=UOGDefinitionLibrary::Get(); auto* Rule=Library?Cast<UOGIndividualRelationshipRuleDefinition>(Library->Resolve(UOGIndividualRelationshipRuleDefinition::SystemId(),RuleId)):nullptr;
    if (!Rule || !Rule->ValidateDefinition(OutError) || !Rule->AcceptedSourceEventTypes.Contains(Source.EventType))
    { if (OutError.IsEmpty()) OutError=TEXT("Relationship consequences require their exact installed source-event rule."); return false; }
    const auto First=Participant(Rule->FirstParticipantBinding,Source,SourceJson,Source.PrimaryEntity);
    const auto Second=Participant(Rule->SecondParticipantBinding,Source,SourceJson,Source.PrimaryEntity);
    if (!Mentions(Source,First) || !Mentions(Source,Second) || First==Second) return Transaction.Commit();
    FCausalRule Causal;
    if (!CausalRule(Store,Source,SourceJson,Rule->System,RuleId,RelationshipKey(First,Second,Rule->RelationshipTypeId,Rule->bSymmetric),WorldTick,{},Causal,OutError)) return false;
    auto Request=MakeShared<FJsonObject>(); Request->SetStringField(TEXT("rule_id"),RuleId.ToString());
    Request->SetStringField(TEXT("source_event_id"),SourceEventId.ToString()); Request->SetStringField(TEXT("first_id"),First.ToString()); Request->SetStringField(TEXT("second_id"),Second.ToString());
    Request->SetStringField(TEXT("relationship_type_id"),Rule->RelationshipTypeId.ToString());
    bool Replayed=false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(RequestId,Replayed,Previous,OutError)) return false;
    if (Replayed)
    {
        TSharedPtr<FJsonObject> Prior;
        if (Previous.EventType!=TEXT("relationship.resolved") || Previous.PrimaryEntity!=First || Previous.WorldTick>WorldTick ||
            !Read(Previous.PayloadJson,Prior,OutError)) return false;
        for (const auto& Pair:Request->Values)
        {
            FString Value;
            if (!Prior->TryGetStringField(Pair.Key,Value) || Value!=Pair.Value->AsString())
            { OutError=TEXT("The relationship request already names a different canonical consequence."); return false; }
        }
        bool Symmetric=false;
        if (!Mentions(Previous,Second) || !Mentions(Previous,SourceEventId) || Previous.WorldTick<Source.WorldTick ||
            (Prior->HasField(TEXT("symmetric")) && (!Prior->TryGetBoolField(TEXT("symmetric"),Symmetric) || Symmetric!=Rule->bSymmetric)))
        { OutError=TEXT("The retained relationship consequence does not match its source or direction."); return false; }
        if (!Prior->HasField(TEXT("symmetric")))
        {
            const TSharedPtr<FJsonObject>* Recorded=nullptr; TSharedPtr<FJsonObject> Actual;
            if (!Prior->TryGetObjectField(TEXT("definition_provenance"),Recorded) ||
                !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Actual,OutError) ||
                !OGIndividualProvenance::Same(*Recorded,Actual))
            { if (OutError.IsEmpty()) OutError=TEXT("The historical relationship direction requires its original admitted rule."); return false; }
        }
        if (Prior->HasField(TEXT("relationship_id")))
        {
            FOGEntityId RecordedId,CurrentId; TSharedPtr<FJsonObject> Current; bool Found=false;
            if (!Id(Prior,TEXT("relationship_id"),RecordedId) || !LoadRelationship(Store,First,Second,Rule->RelationshipTypeId,
                Rule->bSymmetric,WorldTick,CurrentId,Found,Current,OutError) || !Found || RecordedId!=CurrentId)
            { if (OutError.IsEmpty()) OutError=TEXT("The retained relationship receipt does not address this relation."); return false; }
        }
        bOutApplied=true; return Transaction.Commit();
    }
    if (Causal.Found)
    {
        FString Status; Causal.State->TryGetStringField(TEXT("status"),Status);
        bOutApplied=Status==TEXT("applied"); return Transaction.Commit();
    }
    FOGWorldIndividualView A,B;
    if (!ReadIndividual(First,WorldTick,A,OutError) || !ReadIndividual(Second,WorldTick,B,OutError)) return false;
    bool Found=false; FOGEntityId RelationshipId; TSharedPtr<FJsonObject> RelationshipInput;
    if (!LoadRelationship(Store,First,Second,Rule->RelationshipTypeId,Rule->bSymmetric,WorldTick,
        RelationshipId,Found,RelationshipInput,OutError)) return false;
    FOGStrategicRuleContext Context; Context.ActorId=First; Context.SubjectId=First; Context.TargetId=Second;
    Context.LocationId=A.LocationId; Context.WorldTick=WorldTick; Context.PackageHost=Host; Context.Evidence=MakeShared<FJsonObject>();
    if (!BuildIndividualFacts(First,WorldTick,Context.Facts,OutError)) return false;
    TSharedPtr<FJsonObject> Other;
    if (!BuildIndividualFacts(Second,WorldTick,Other,OutError)) return false;
    Context.Facts->SetObjectField(TEXT("other"),Other); Context.Facts->SetObjectField(TEXT("relationship"),RelationshipInput);
    Context.Facts->SetObjectField(TEXT("source_outcome"),SourceJson); bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Rule->EligibilityJson,Context,Eligible,OutError)) return false;
    if (!Eligible) return Transaction.Commit();
    bool Affordable=false; TArray<TSharedPtr<FJsonValue>> SelectedCosts;
    if (!CanPay(Store,Context.ActorId,Rule->Costs,WorldTick,Affordable,SelectedCosts,OutError)) return false;
    if (!Affordable) return Transaction.Commit();
    if (!MarkCausalRule(Store,Causal,TEXT("resolving"),RequestId,WorldTick,OutError)) return false;
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,OutError)) return false;
    TSharedPtr<FJsonObject> ChangedFacts;
    if (!RelationshipChanges(*Rule,RelationshipInput,SourceEventId,RequestId,WorldTick,ChangedFacts,OutError)) return false;
    Request->SetObjectField(TEXT("definition_provenance"),Provenance);
    Request->SetStringField(TEXT("root_cause_event_id"),Causal.Root.ToString());
    Request->SetStringField(TEXT("relationship_id"),RelationshipId.ToString());
    Request->SetBoolField(TEXT("symmetric"),Rule->bSymmetric);
    Request->SetObjectField(TEXT("changed_facts"),ChangedFacts);
    Request->SetArrayField(TEXT("consumed_resources"),SelectedCosts); Request->SetObjectField(TEXT("world_state_inputs"),Context.Evidence);
    if (!ReceiptEffects(Rule->Effects,Context,Request,OutError) ||
        !Emit(Store,RequestId,TEXT("relationship.resolved"),First,WorldTick,Request,{Second,SourceEventId,Causal.Root},OutError)) return false;
    bool EffectsApplied=false; FString FailureReason;
    if (!ExecuteEffects(Rule->Effects,Execute,Context,RequestId,EffectsApplied,FailureReason,OutError)) return false;
    if (!EffectsApplied) return Blocked(Store,Transaction,TEXT("relationship.blocked"),First,SourceEventId,RuleId,RequestId,
        WorldTick,FailureReason,A.ContractRulerId,Causal,OutError);
    if (!Spend(Store,Context.ActorId,Rule->Costs,WorldTick,OutError)) return false;
    // An effect may have resolved a different meaningful fact on this pair.
    FOGEntityId CurrentId; TSharedPtr<FJsonObject> CurrentRelationship;
    if (!LoadRelationship(Store,First,Second,Rule->RelationshipTypeId,Rule->bSymmetric,WorldTick,
        CurrentId,Found,CurrentRelationship,OutError)) return false;
    if (CurrentId!=RelationshipId)
    { OutError=TEXT("Relationship identity changed while applying consequences."); return false; }
    auto CurrentFacts=Child(CurrentRelationship,TEXT("facts"));
    for (const auto& Change:ChangedFacts->Values) CurrentFacts->SetField(Change.Key,Change.Value);
    CurrentRelationship->SetStringField(TEXT("first_id"),First.ToString()); CurrentRelationship->SetStringField(TEXT("second_id"),Second.ToString());
    CurrentRelationship->SetStringField(TEXT("type_id"),Rule->RelationshipTypeId.ToString()); CurrentRelationship->SetBoolField(TEXT("symmetric"),Rule->bSymmetric);
    CurrentRelationship->SetBoolField(TEXT("direction_bound"),true);
    PutInteger(CurrentRelationship,TEXT("updated_world_tick"),WorldTick); CurrentRelationship->SetObjectField(TEXT("provenance"),Provenance);
    if (!Save(Store,RelationshipId,TEXT("relationship_state"),WorldTick,CurrentRelationship,OutError)) return false;
    if (!Rule->ReportSummary.IsEmpty() && A.ContractRulerId.IsValid())
    {
        auto ReportPayload=MakeShared<FJsonObject>(); ReportPayload->SetStringField(TEXT("summary"),Rule->ReportSummary.ToString());
        ReportPayload->SetStringField(TEXT("relationship_id"),RelationshipId.ToString());
        FOGEntityId Report;
        if (!FOGReportService(Store).CreateReport(A.ContractRulerId,RequestId,TEXT("relationship"),0,WorldTick,Write(ReportPayload),Report,OutError)) return false;
    }
    if (!MarkCausalRule(Store,Causal,TEXT("applied"),RequestId,WorldTick,OutError)) return false;
    bOutApplied=true; return Transaction.Commit();
}

bool FOGCharacterWorldStateService::ObserveCanonicalEvent(const FOGEntityId& SourceEventId,int64 WorldTick,
    const FOGWorldStrategicEffectExecutor& Execute,FString& OutError,FOGOptionalPackageHost* Host,bool* OutApplied,
    TSharedPtr<FJsonObject>* OutAppliedConsequences)
{
    if (OutApplied) *OutApplied=false; bool Changed=false;
    auto Actual=MakeShared<FJsonObject>(); Actual->SetArrayField(TEXT("consequence_scopes"),{}); Actual->SetArrayField(TEXT("selected_costs"),{});
    if (OutAppliedConsequences) *OutAppliedConsequences=Actual;
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    FOGWorldEvent Source; TSharedPtr<FJsonObject> Payload;
    if (!Event(Store,SourceEventId,WorldTick,Source,Payload,OutError)) return false;
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return Transaction.Commit();
    struct FLifePlan { FOGEntityId Subject,Request; const UOGIndividualLifecycleRuleDefinition* Rule=nullptr; };
    struct FRelationshipPlan { FOGEntityId Request; const UOGIndividualRelationshipRuleDefinition* Rule=nullptr; };
    TArray<FLifePlan> LifePlans; TArray<FRelationshipPlan> RelationshipPlans;
    TArray<UDataAsset*> Rules; OrderedDefinitions(*Library,UOGIndividualLifecycleRuleDefinition::SystemId(),UOGIndividualLifecycleRuleDefinition::StaticClass(),Rules);
    TArray<FOGEntityId> Subjects=Source.RelatedEntities; if (Source.PrimaryEntity.IsValid()) Subjects.AddUnique(Source.PrimaryEntity);
    Subjects.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (auto* Asset:Rules)
    {
        auto* Rule=Cast<UOGIndividualLifecycleRuleDefinition>(Asset);
        if (!Rule || !Rule->AcceptedSourceEventTypes.Contains(Source.EventType)) continue;
        for (const auto& Subject:Subjects)
        {
            bool Found=false; FName Kind; FString State; int64 Revision=0;
            if (!Store.TryReadEntity(Subject,Found,Kind,State,Revision,OutError)) return false;
            if (!Found || !Rule->SubjectKinds.Contains(Kind)) continue;
            const auto Request=StableId(TEXT("individual_rule_from_event"),SourceEventId.ToString()+Subject.ToString()+Rule->DefinitionId.ToString());
            FOGWorldEvent Previous; if (!Store.TryReadWorldEvent(Request,Found,Previous,OutError)) return false;
            if (Found) continue;
            FOGWorldIndividualView View; FOGStrategicRuleContext Context; bool Eligible=false,Affordable=false;
            TArray<TSharedPtr<FJsonValue>> Costs;
            if (!LifeContext(Store,*Rule,Subject,Source,Payload,WorldTick,View,Context,Eligible,OutError,Host)) return false;
            if (Eligible && !CanPay(Store,Context.ActorId,Rule->Costs,WorldTick,Affordable,Costs,OutError)) return false;
            if (Eligible && Affordable) LifePlans.Add({Subject,Request,Rule});
        }
    }
    Rules.Reset(); OrderedDefinitions(*Library,UOGIndividualRelationshipRuleDefinition::SystemId(),UOGIndividualRelationshipRuleDefinition::StaticClass(),Rules);
    for (auto* Asset:Rules)
    {
        auto* Rule=Cast<UOGIndividualRelationshipRuleDefinition>(Asset);
        if (!Rule || !Rule->AcceptedSourceEventTypes.Contains(Source.EventType)) continue;
        const auto Request=StableId(TEXT("relationship_from_event"),SourceEventId.ToString()+Rule->DefinitionId.ToString());
        bool Found=false; FOGWorldEvent Previous; if (!Store.TryReadWorldEvent(Request,Found,Previous,OutError)) return false;
        if (Found) continue;
        FOGStrategicRuleContext Context; bool Eligible=false,Affordable=false; TArray<TSharedPtr<FJsonValue>> Costs;
        if (!RelationshipContext(Store,*Rule,Source,Payload,WorldTick,Context,Eligible,OutError,Host)) return false;
        if (Eligible && !CanPay(Store,Context.ActorId,Rule->Costs,WorldTick,Affordable,Costs,OutError)) return false;
        if (Eligible && Affordable) RelationshipPlans.Add({Request,Rule});
    }
    // Eligibility is frozen before any mutation in this source observation.
    // Newly eligible causal chains enter through the new receipts we emit.
    const TArray<TSharedPtr<FJsonValue>>* Origins=nullptr;
    if (Payload->TryGetArrayField(TEXT("individual_origins"),Origins))
        for (int32 I=0;I<Origins->Num();++I)
        {
            bool Found=false; FOGWorldEvent Previous;
            if (!Store.TryReadWorldEvent(StableId(TEXT("individual_origin_receipt"),SourceEventId.ToString()+TEXT(":")+LexToString(I)),Found,Previous,OutError)) return false;
            if (Found) continue;
            FOGEntityId Individual; if (!GenerateIndividual(SourceEventId,I,WorldTick,Individual,OutError,Host)) return false; Changed=true;
        }
    const auto RetainApplied=[&](const TSharedPtr<FJsonObject>& Description)
    {
        for (const TCHAR* Key:{TEXT("consequence_scopes"),TEXT("selected_costs")})
        { const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr; if (Description->TryGetArrayField(Key,Rows)) AppendValues(Actual,Key,*Rows); }
    };
    for (const auto& Plan:LifePlans)
    {
        FOGWorldIndividualView View; FOGStrategicRuleContext Context; bool Eligible=false;
        if (!LifeContext(Store,*Plan.Rule,Plan.Subject,Source,Payload,WorldTick,View,Context,Eligible,OutError,Host)) return false;
        if (!Eligible) continue;
        auto Description=MakeShared<FJsonObject>();
        const auto Affected=AvailabilityLoss(View,*Plan.Rule)?(View.ContractRulerId.IsValid()?View.ContractRulerId:Plan.Subject):FOGEntityId();
        TSharedPtr<FJsonObject> Projected;
        if (!ProjectedLife(Store,*Plan.Rule,Context,View,SourceEventId,Projected,OutError)) return false;
        if (!Consequences(Store,Plan.Rule->Effects,Plan.Rule->Costs,Context,Affected,Plan.Rule->RequestedIrreversibleLossBps,
            Plan.Rule->MaximumOfflineLossBps,Plan.Rule->bProtectedCatastrophicCollapse,-1,Plan.Subject,Projected,Description,OutError)) return false;
        bool Applied=false;
        if (!ApplyIndividualRule(Plan.Subject,Plan.Rule->DefinitionId,SourceEventId,Plan.Request,WorldTick,Execute,Applied,OutError,Host)) return false;
        if (Applied) { Changed=true; RetainApplied(Description); }
    }
    for (const auto& Plan:RelationshipPlans)
    {
        FOGStrategicRuleContext Context; bool Eligible=false;
        if (!RelationshipContext(Store,*Plan.Rule,Source,Payload,WorldTick,Context,Eligible,OutError,Host)) return false;
        if (!Eligible) continue;
        auto Description=MakeShared<FJsonObject>();
        TSharedPtr<FJsonObject> Projected;
        if (!ProjectedRelationship(Store,*Plan.Rule,Context,SourceEventId,Plan.Request,Projected,OutError)) return false;
        if (!Consequences(Store,Plan.Rule->Effects,Plan.Rule->Costs,Context,{},Plan.Rule->RequestedIrreversibleLossBps,
            Plan.Rule->MaximumOfflineLossBps,Plan.Rule->bProtectedCatastrophicCollapse,-1,Context.ActorId,Projected,Description,OutError)) return false;
        bool Applied=false;
        if (!ApplyRelationshipRule(Plan.Rule->DefinitionId,SourceEventId,Plan.Request,WorldTick,Execute,Applied,OutError,Host)) return false;
        if (Applied) { Changed=true; RetainApplied(Description); }
    }
    AggregateScopes(Actual);
    if (!Transaction.Commit()) return false;
    if (OutApplied) *OutApplied=Changed; return true;
}

bool FOGCharacterWorldStateService::WatchesIndividualEventType(FName EventType,bool& bOutWatches,FString& OutError,FOGOptionalPackageHost* Host)
{
    bOutWatches=false; auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return true;
    TArray<UDataAsset*> Rules;
    Library->List(UOGWorldIndividualOriginDefinition::SystemId(),UOGWorldIndividualOriginDefinition::StaticClass(),Rules);
    for (auto* Asset:Rules) if (const auto* Rule=Cast<UOGWorldIndividualOriginDefinition>(Asset))
        if (Rule->AcceptedSourceEventTypes.Contains(EventType)) { bOutWatches=true; return true; }
    Rules.Reset(); Library->List(UOGIndividualLifecycleRuleDefinition::SystemId(),UOGIndividualLifecycleRuleDefinition::StaticClass(),Rules);
    for (auto* Asset:Rules) if (const auto* Rule=Cast<UOGIndividualLifecycleRuleDefinition>(Asset))
        if (Rule->AcceptedSourceEventTypes.Contains(EventType)) { bOutWatches=true; return true; }
    Rules.Reset(); Library->List(UOGIndividualRelationshipRuleDefinition::SystemId(),UOGIndividualRelationshipRuleDefinition::StaticClass(),Rules);
    for (auto* Asset:Rules) if (const auto* Rule=Cast<UOGIndividualRelationshipRuleDefinition>(Asset))
        if (Rule->AcceptedSourceEventTypes.Contains(EventType)) { bOutWatches=true; return true; }
    return true;
}

bool FOGCharacterWorldStateService::DescribeCanonicalEvent(const FOGEntityId& SourceEventId,int64 WorldTick,
    TSharedPtr<FJsonObject>& Out,FString& OutError,FOGOptionalPackageHost* Host) const
{
    Out=MakeShared<FJsonObject>(); Out->SetArrayField(TEXT("consequence_scopes"),{}); Out->SetArrayField(TEXT("selected_costs"),{});
    FOGWorldEvent Source; TSharedPtr<FJsonObject> Payload;
    if (!Event(Store,SourceEventId,WorldTick,Source,Payload,OutError)) return false;
    Out->SetStringField(TEXT("source_event_id"),SourceEventId.ToString()); PutInteger(Out,TEXT("source_world_tick"),Source.WorldTick);
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return true;
    TArray<FOGEntityId> Subjects=Source.RelatedEntities; if (Source.PrimaryEntity.IsValid()) Subjects.AddUnique(Source.PrimaryEntity);
    Subjects.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    TArray<UDataAsset*> Rules; OrderedDefinitions(*Library,UOGIndividualLifecycleRuleDefinition::SystemId(),UOGIndividualLifecycleRuleDefinition::StaticClass(),Rules);
    TArray<TSharedPtr<FJsonValue>> Evidence;
    for (auto* Asset:Rules)
    {
        const auto* Rule=Cast<UOGIndividualLifecycleRuleDefinition>(Asset);
        if (!Rule || !Rule->AcceptedSourceEventTypes.Contains(Source.EventType)) continue;
        for (const auto& Subject:Subjects)
        {
            bool Found=false; FName Kind; FString State; int64 Revision=0;
            if (!Store.TryReadEntity(Subject,Found,Kind,State,Revision,OutError)) return false;
            if (!Found || !Rule->SubjectKinds.Contains(Kind)) continue;
            FOGWorldEvent Applied;
            if (!Store.TryReadWorldEvent(StableId(TEXT("individual_rule_from_event"),SourceEventId.ToString()+Subject.ToString()+Rule->DefinitionId.ToString()),Found,Applied,OutError)) return false;
            if (Found) continue;
            FOGWorldIndividualView View; FOGStrategicRuleContext Context; bool Eligible=false;
            if (!LifeContext(Store,*Rule,Subject,Source,Payload,WorldTick,View,Context,Eligible,OutError,Host)) return false;
            if (!Eligible) continue;
            const auto Affected=AvailabilityLoss(View,*Rule)?(View.ContractRulerId.IsValid()?View.ContractRulerId:Subject):FOGEntityId();
            TSharedPtr<FJsonObject> Projected;
            if (!ProjectedLife(Store,*Rule,Context,View,SourceEventId,Projected,OutError)) return false;
            // Observation now is not proof that this future consequence was
            // evaluated and locked before a player's absence.
            if (!Consequences(Store,Rule->Effects,Rule->Costs,Context,Affected,Rule->RequestedIrreversibleLossBps,
                Rule->MaximumOfflineLossBps,Rule->bProtectedCatastrophicCollapse,-1,Subject,Projected,Out,OutError)) return false;
            auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("rule_id"),Rule->DefinitionId.ToString());
            Row->SetStringField(TEXT("subject_id"),Subject.ToString()); Row->SetObjectField(TEXT("inputs"),Context.Evidence);
            Evidence.Add(MakeShared<FJsonValueObject>(Row));
        }
    }
    Rules.Reset(); OrderedDefinitions(*Library,UOGIndividualRelationshipRuleDefinition::SystemId(),UOGIndividualRelationshipRuleDefinition::StaticClass(),Rules);
    for (auto* Asset:Rules)
    {
        const auto* Rule=Cast<UOGIndividualRelationshipRuleDefinition>(Asset);
        if (!Rule || !Rule->AcceptedSourceEventTypes.Contains(Source.EventType)) continue;
        bool Found=false; FOGWorldEvent Applied;
        if (!Store.TryReadWorldEvent(StableId(TEXT("relationship_from_event"),SourceEventId.ToString()+Rule->DefinitionId.ToString()),Found,Applied,OutError)) return false;
        if (Found) continue;
        FOGStrategicRuleContext Context; bool Eligible=false;
        if (!RelationshipContext(Store,*Rule,Source,Payload,WorldTick,Context,Eligible,OutError,Host)) return false;
        if (!Eligible) continue;
        TSharedPtr<FJsonObject> Projected;
        const auto Request=StableId(TEXT("relationship_from_event"),SourceEventId.ToString()+Rule->DefinitionId.ToString());
        if (!ProjectedRelationship(Store,*Rule,Context,SourceEventId,Request,Projected,OutError)) return false;
        if (!Consequences(Store,Rule->Effects,Rule->Costs,Context,{},Rule->RequestedIrreversibleLossBps,
            Rule->MaximumOfflineLossBps,Rule->bProtectedCatastrophicCollapse,-1,Context.ActorId,Projected,Out,OutError)) return false;
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("rule_id"),Rule->DefinitionId.ToString());
        Row->SetStringField(TEXT("first_id"),Context.ActorId.ToString()); Row->SetStringField(TEXT("second_id"),Context.TargetId.ToString());
        Row->SetObjectField(TEXT("inputs"),Context.Evidence); Evidence.Add(MakeShared<FJsonValueObject>(Row));
    }
    Out->SetArrayField(TEXT("due_state_inputs"),Evidence); AggregateScopes(Out); return true;
}

bool FOGCharacterWorldStateService::DescribeIndividualTransition(const FOGEntityId& TransitionId,int64 WorldTick,
    TSharedPtr<FJsonObject>& Out,FString& OutError,FOGOptionalPackageHost* Host) const
{
    Out=MakeShared<FJsonObject>(); Out->SetArrayField(TEXT("consequence_scopes"),{}); Out->SetArrayField(TEXT("selected_costs"),{});
    bool Found=false; TSharedPtr<FJsonObject> Pending; FOGEntityId Entity,SourceId,Location; FString RuleId,Status; int64 Due=0;
    if (!Load(Store,TransitionId,TEXT("individual_transition"),Found,Pending,OutError) || !Found ||
        !Id(Pending,TEXT("entity_id"),Entity) || !Id(Pending,TEXT("source_event_id"),SourceId) || !Id(Pending,TEXT("location_id"),Location) ||
        !Pending->TryGetStringField(TEXT("pending_rule_id"),RuleId) || !Pending->TryGetStringField(TEXT("status"),Status) ||
        !Integer(Pending,TEXT("next_due_tick"),Due)) return false;
    if (Status!=TEXT("pending")) return true;
    if (Pending->HasField(TEXT("started_world_tick")))
    {
        int64 Start=0,Duration=0;
        if (!Integer(Pending,TEXT("started_world_tick"),Start) || !Integer(Pending,TEXT("delay_local_ticks"),Duration) ||
            !LocalDeadline(Store,Location,Start,Duration,Due,OutError)) return false;
    }
    if (Due>WorldTick) return true;
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Rule=Library?Cast<UOGIndividualLifecycleRuleDefinition>(Library->Resolve(UOGIndividualLifecycleRuleDefinition::SystemId(),FOGContentId(RuleId))):nullptr;
    if (!Rule) { OutError=TEXT("The pending individual's installed lifecycle rule is unavailable."); return false; }
    FOGWorldEvent Source; TSharedPtr<FJsonObject> Payload;
    if (!Event(Store,SourceId,WorldTick,Source,Payload,OutError)) return false;
    FOGWorldIndividualView View; FOGStrategicRuleContext Context; bool Eligible=false;
    const auto CausalAction=FollowupCause(TransitionId,Due);
    if (!LifeContext(Store,*Rule,Entity,Source,Payload,WorldTick,View,Context,Eligible,OutError,Host,CausalAction)) return false;
    Out->SetObjectField(TEXT("due_state_inputs"),Context.Evidence?Context.Evidence:MakeShared<FJsonObject>());
    if (!Eligible) return true;
    int64 LockedAt=-1;
    if (Pending->HasField(TEXT("causally_locked_at")))
    {
        bool Locked=false; auto Cause=Context; Cause.Evidence=MakeShared<FJsonObject>();
        if (!Integer(Pending,TEXT("causally_locked_at"),LockedAt) ||
            !FOGStrategicRuleExecution::Evaluate(Store,Rule->CausallyLockedPredicateJson,Cause,Locked,OutError)) return false;
        if (!Locked || Cause.Evidence->Values.IsEmpty()) LockedAt=-1;
        else Out->SetObjectField(TEXT("causal_evidence"),Child(Pending,TEXT("causal_evidence")));
    }
    const auto Affected=AvailabilityLoss(View,*Rule)?(View.ContractRulerId.IsValid()?View.ContractRulerId:Entity):FOGEntityId();
    TSharedPtr<FJsonObject> Projected;
    if (!ProjectedLife(Store,*Rule,Context,View,SourceId,Projected,OutError,CausalAction)) return false;
    return Consequences(Store,Rule->Effects,Rule->Costs,Context,Affected,Rule->RequestedIrreversibleLossBps,
        Rule->MaximumOfflineLossBps,Rule->bProtectedCatastrophicCollapse,LockedAt,Entity,Projected,Out,OutError);
}

bool FOGCharacterWorldStateService::AdvanceIndividual(const FOGEntityId& TransitionId,int64 WorldTick,
    const FOGWorldStrategicEffectExecutor& Execute,FString& OutError,FOGOptionalPackageHost* Host,bool* OutApplied)
{
    if (OutApplied) *OutApplied=false;
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    if (!RefreshIndividualDeadline(TransitionId,WorldTick,OutError)) return false;
    bool Found=false; TSharedPtr<FJsonObject> Pending; FOGEntityId Entity,Source,Location; FString RuleText,Status; int64 Due=0;
    if (!Load(Store,TransitionId,TEXT("individual_transition"),Found,Pending,OutError) || !Found ||
        !Id(Pending,TEXT("entity_id"),Entity) || !Id(Pending,TEXT("source_event_id"),Source) ||
        !Id(Pending,TEXT("location_id"),Location) || !Pending->TryGetStringField(TEXT("pending_rule_id"),RuleText) ||
        !Pending->TryGetStringField(TEXT("status"),Status) || !Integer(Pending,TEXT("next_due_tick"),Due)) return false;
    if (Status!=TEXT("pending") || Due>WorldTick) return Transaction.Commit();
    bool Applied=false; const auto Request=StableId(TEXT("individual_followup"),TransitionId.ToString()+TEXT(":")+LexToString(Due));
    const auto CausalAction=FollowupCause(TransitionId,Due);
    auto ActionPayload=MakeShared<FJsonObject>(); ActionPayload->SetStringField(TEXT("transition_id"),TransitionId.ToString());
    ActionPayload->SetStringField(TEXT("source_event_id"),Source.ToString()); ActionPayload->SetStringField(TEXT("rule_id"),RuleText);
    PutInteger(ActionPayload,TEXT("due_world_tick"),Due);
    bool ExistingAction=false;
    if (!Receipt(Store,CausalAction,TEXT("individual.followup_due"),Entity,WorldTick,ActionPayload,ExistingAction,OutError)) return false;
    if (!ExistingAction && !Emit(Store,CausalAction,TEXT("individual.followup_due"),Entity,WorldTick,ActionPayload,{Source,TransitionId,Location},OutError)) return false;
    bool PreviousApplication=false; FOGWorldEvent PreviousReceipt;
    if (!Store.TryReadWorldEvent(Request,PreviousApplication,PreviousReceipt,OutError)) return false;
    if (!ApplyIndividualRuleInternal(Entity,FOGContentId(RuleText),Source,Request,WorldTick,Execute,Applied,OutError,Host,CausalAction)) return false;
    if (Applied)
    { Pending->SetStringField(TEXT("status"),TEXT("completed")); PutInteger(Pending,TEXT("next_due_tick"),-1); Pending->SetStringField(TEXT("receipt_id"),Request.ToString()); }
    else
    {
        auto* Library=UOGDefinitionLibrary::Get(); auto* Rule=Library?Cast<UOGIndividualLifecycleRuleDefinition>(Library->Resolve(UOGIndividualLifecycleRuleDefinition::SystemId(),FOGContentId(RuleText))):nullptr;
        if (!Rule) { OutError=TEXT("The retained individual followup rule is unavailable."); return false; }
        if (Rule->RetryDelayLocalTicks>0)
        {
            if (!LocalDeadline(Store,Location,WorldTick,Rule->RetryDelayLocalTicks,Due,OutError)) return false;
            PutInteger(Pending,TEXT("next_due_tick"),Due); PutInteger(Pending,TEXT("started_world_tick"),WorldTick);
            PutInteger(Pending,TEXT("delay_local_ticks"),Rule->RetryDelayLocalTicks);
        }
        else { Pending->SetStringField(TEXT("status"),TEXT("conditions_unsatisfied")); PutInteger(Pending,TEXT("next_due_tick"),-1); }
    }
    PutInteger(Pending,TEXT("updated_world_tick"),WorldTick);
    if (!Save(Store,TransitionId,TEXT("individual_transition"),WorldTick,Pending,OutError)) return false;
    if (!Transaction.Commit()) return false;
    if (OutApplied) *OutApplied=Applied && !PreviousApplication; return true;
}

bool FOGCharacterWorldStateService::RefreshIndividualDeadline(const FOGEntityId& TransitionId,int64 WorldTick,FString& OutError)
{
    bool Found=false; TSharedPtr<FJsonObject> Pending; FString Status;
    if (!Load(Store,TransitionId,TEXT("individual_transition"),Found,Pending,OutError) || !Found) return false;
    if (!Pending->TryGetStringField(TEXT("status"),Status) || Status!=TEXT("pending") || !Pending->HasField(TEXT("started_world_tick"))) return true;
    int64 Start=0,Duration=0,Due=0,Previous=0; FOGEntityId Location;
    if (!Integer(Pending,TEXT("started_world_tick"),Start) || !Integer(Pending,TEXT("delay_local_ticks"),Duration) ||
        !Integer(Pending,TEXT("next_due_tick"),Previous) || !Id(Pending,TEXT("location_id"),Location)) return false;
    if (Start>WorldTick) return true;
    if (!LocalDeadline(Store,Location,Start,Duration,Due,OutError)) return false;
    if (Due==Previous) return true;
    PutInteger(Pending,TEXT("next_due_tick"),Due);
    return Save(Store,TransitionId,TEXT("individual_transition"),WorldTick,Pending,OutError);
}

bool FOGCharacterWorldStateService::CanCommandIndividual(const FOGEntityId& RulerId,const FOGEntityId& EntityId,
    int64 WorldTick,FName Permission,bool& bOutAllowed,FString& OutError) const
{
    bOutAllowed=false; if (!CurrentTick(Store,WorldTick,OutError)) return false;
    if (!CanManageIndividual(RulerId,EntityId,WorldTick,Permission,bOutAllowed,OutError)) return false;
    if (!bOutAllowed) return true;
    FOGWorldIndividualView View;
    if (!ReadIndividual(EntityId,WorldTick,View,OutError)) return false;
    bOutAllowed=View.bAvailable; return true;
}

bool FOGCharacterWorldStateService::CanManageIndividual(const FOGEntityId& RulerId,const FOGEntityId& EntityId,
    int64 WorldTick,FName Permission,bool& bOutAllowed,FString& OutError) const
{
    bOutAllowed=false;
    if (!RulerId.IsValid() || !EntityId.IsValid()) { OutError=TEXT("Individual management requires actual owner and subject identities."); return false; }
    if (!CurrentTick(Store,WorldTick,OutError)) return false;
    FOGWorldIndividualView View;
    if (!ReadIndividual(EntityId,WorldTick,View,OutError)) return false;
    bool Found=false; FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(EntityId,Found,Copy,OutError)) return false;
    if (Found && (Copy.ManifestationId!=EntityId || !Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>WorldTick)) return true;
    if (RulerId==EntityId || View.ContractRulerId==RulerId) { bOutAllowed=true; return true; }
    if (!View.ContractRulerId.IsValid()) return true;
    TArray<FOGEntityId> Owners;
    if (!FOGSovereigntyService(Store).ListContractRulers(RulerId,WorldTick,Permission,Owners,OutError)) return false;
    bOutAllowed=Owners.Contains(View.ContractRulerId); return true;
}

bool FOGCharacterWorldStateService::ListContractIndividuals(const FOGEntityId& RulerId,int64 WorldTick,
    TArray<FOGWorldIndividualView>& Out,FString& OutError) const
{
    Out.Reset(); if (!CurrentTick(Store,WorldTick,OutError)) return false;
    TArray<FOGEntityId> Owners,Contracts;
    if (!FOGSovereigntyService(Store).ListContractRulers(RulerId,WorldTick,NAME_None,Owners,OutError) ||
        !Store.ListEntityIdsByKind(TEXT("individual_contract"),Contracts,OutError)) return false;
    for (const auto& ContractId:Contracts)
    {
        bool Found=false; TSharedPtr<FJsonObject> Contract; FOGEntityId Entity,Owner; FString Status;
        if (!Load(Store,ContractId,TEXT("individual_contract"),Found,Contract,OutError) || !Found ||
            !Id(Contract,TEXT("entity_id"),Entity) || !Id(Contract,TEXT("owner_id"),Owner)) return false;
        if (!Owners.Contains(Owner) || !Contract->TryGetStringField(TEXT("status"),Status) || Status!=TEXT("active")) continue;
        FOGWorldIndividualView View; if (!ReadIndividual(Entity,WorldTick,View,OutError)) return false;
        Out.Add(MoveTemp(View));
    }
    return true;
}
