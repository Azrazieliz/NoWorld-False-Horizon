#include "OGContinuityAdmission.h"
#include "OGSovereigntyJson.h"
#include "World/OGWorldIndividualDefinitions.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGExistentialContinuity.h"

namespace OGContinuityAdmission
{
using namespace OGSovereigntyJson;

namespace
{
constexpr const TCHAR* Schema=TEXT("noworld.continuity_activation.v1");
using FReceiptObject=TSharedPtr<FJsonObject>;
FReceiptObject Object(const FReceiptObject& Parent,const TCHAR* Key)
{
    const FReceiptObject* Value=nullptr;
    return Parent && Parent->TryGetObjectField(Key,Value) && Value?*Value:FReceiptObject();
}
bool Same(const FReceiptObject& Row,const TCHAR* Key,const FString& Expected)
{
    FString Value;
    return Row && Row->TryGetStringField(Key,Value) && Value==Expected;
}
bool Provenance(const FReceiptObject& Record,const TCHAR* Key,FName System)
{
    FString Definition;
    const auto Source=Object(Record,TEXT("definition_provenance"));
    return Source && Record->TryGetStringField(Key,Definition) && FOGContentId(Definition).IsValid() &&
        Same(Source,TEXT("definition_id"),Definition) && Same(Source,TEXT("definition_system"),System.ToString()) &&
        Object(Source,TEXT("package_versions")).IsValid() && Source->HasTypedField<EJson::Array>(TEXT("definition_sources"));
}
bool Mentions(const FOGWorldEvent& Event,const FOGEntityId& Id)
{ return Id.IsValid() && (Event.PrimaryEntity==Id || Event.RelatedEntities.Contains(Id)); }

bool Earlier(const IOGWorldStore& Store,const FOGWorldEvent& Activation,const FOGEntityId& Id,
    FOGWorldEvent& Out,FString& Error)
{
    bool Found=false,Comparable=false,Precedes=false;
    return Id.IsValid() && Id!=Activation.EventId && Activation.RelatedEntities.Contains(Id) &&
        Store.TryReadWorldEvent(Id,Found,Out,Error) && Found && Out.EventId==Id &&
        Out.WorldTick>=0 && Out.WorldTick<=Activation.WorldTick &&
        Store.WasEventAppendedBefore(Id,Activation.EventId,Comparable,Precedes,Error) && Comparable && Precedes;
}

bool RolesOf(const FReceiptObject& Selected,TMap<FString,FOGEntityId>& Roles)
{
    Roles.Reset(); TArray<FReceiptObject> Pending={Selected};
    while (!Pending.IsEmpty())
    {
        const auto Current=Pending.Pop(EAllowShrinking::No);
        FOGEntityId Actual; FString Route;
        const auto State=Object(Current,TEXT("canonical_state"));
        if (!State || !Id(Current,TEXT("mechanism_id"),Actual) ||
            !Current->TryGetStringField(TEXT("route_id"),Route) || !FOGContentId(Route).IsValid() ||
            !Object(Current,TEXT("qualification_inputs")) ||
            !Same(State,State->HasField(TEXT("canonical_entity_id"))?TEXT("canonical_entity_id"):TEXT("item_id"),Actual.ToString()))
            return false;
        if (!Current->HasField(TEXT("companions"))) continue;
        const auto Children=Object(Current,TEXT("companions"));
        if (!Children || Children->Values.IsEmpty()) return false;
        for (const auto& Child:Children->Values)
        {
            FOGEntityId Entity;
            const auto Node=Object(Children,*Child.Key);
            if (!Child.Key.StartsWith(TEXT("continuity_"),ESearchCase::CaseSensitive) ||
                Child.Key.Len()<=11 || Child.Key.TrimStartAndEnd()!=Child.Key ||
                !Node || !Id(Node,TEXT("mechanism_id"),Entity)) return false;
            const auto* Existing=Roles.Find(Child.Key);
            if (Existing && *Existing!=Entity) return false;
            Roles.Add(Child.Key,Entity); Pending.Add(Node);
        }
    }
    return true;
}
}

FOGEntityId Participant(const FString& Binding,const FOGWorldEvent& Source,const FReceiptObject& Payload,const FOGEntityId& Subject)
{
    if (Binding==TEXT("source_primary")) return Source.PrimaryEntity;
    if (Binding==TEXT("subject")) return Subject;
    if (!Binding.StartsWith(TEXT("payload."))) return {};
    TArray<FString> Parts; Binding.Mid(8).ParseIntoArray(Parts,TEXT("."),true); auto Cursor=Payload;
    for (int32 I=0;I<Parts.Num();++I)
    {
        if (I==Parts.Num()-1) { FOGEntityId Result; return Id(Cursor,*Parts[I],Result)?Result:FOGEntityId(); }
        Cursor=Object(Cursor,*Parts[I]);
        if (!Cursor) return {};
    }
    return {};
}

bool Project(const UOGIndividualLifecycleRuleDefinition& Rule,const FOGWorldIndividualView& Before,
    const FOGStrategicRuleContext& Context,const FReceiptObject& Payload,TArray<FOGEntityId>* Related,FString& Error)
{
    const auto Mechanism=Context.Bindings.FindRef(TEXT("mechanism"));
    if (!Mechanism.IsValid()) return true; // Ordinary, independently sourced consequences remain unchanged.
    const auto Selected=Object(Object(Context.Evidence,TEXT("existential_continuity")),TEXT("selected_mechanism"));
    TMap<FString,FOGEntityId> Roles; FString Route;
    if (!Selected || !Same(Selected,TEXT("mechanism_id"),Mechanism.ToString()) ||
        !Same(Selected,TEXT("subject_id"),Before.EntityId.ToString()) || !Same(Selected,TEXT("life_id"),Before.LifeId.ToString()) ||
        !RolesOf(Selected,Roles) || !Selected->TryGetStringField(TEXT("route_id"),Route) ||
        (Rule.ContinuityRouteId.IsValid() && Route!=Rule.ContinuityRouteId.ToString()))
    { Error=TEXT("The continuation lost its qualified individual, route or compound mechanism."); return false; }
    Payload->SetStringField(TEXT("continuity_activation_schema"),Schema);
    Payload->SetStringField(TEXT("continuity_life_id"),Before.LifeId.ToString());
    Payload->SetStringField(TEXT("continuity_mechanism_id"),Mechanism.ToString());
    Payload->SetStringField(TEXT("continuity_route_id"),Route);
    if (Related) Related->AddUnique(Mechanism);
    auto Bound=MakeShared<FJsonObject>(); auto Directed=MakeShared<FJsonObject>();
    if (!Rule.ContinuityMechanismBinding.IsEmpty())
        Directed->SetStringField(TEXT("mechanism"),Rule.ContinuityMechanismBinding);
    TArray<FString> Keys; Roles.GetKeys(Keys); Keys.Sort();
    for (const auto& Key:Keys)
    {
        const auto& IdOfRole=Roles.FindChecked(Key);
        const FName Role(*Key);
        if (Context.Bindings.FindRef(Role)!=IdOfRole)
        { Error=TEXT("The qualifying continuation and its executable consequence participants differ."); return false; }
        Bound->SetStringField(Key,IdOfRole.ToString());
        if (const auto* Binding=Rule.ContinuityCompanionBindings.Find(Role)) Directed->SetStringField(Key,*Binding);
        if (Related) Related->AddUnique(IdOfRole);
    }
    if (Directed->Values.Num()!=Rule.ContinuityCompanionBindings.Num()+int32(!Rule.ContinuityMechanismBinding.IsEmpty()))
    { Error=TEXT("A directed intervention was absent from the qualified mechanism."); return false; }
    Payload->SetObjectField(TEXT("continuity_roles"),Bound);
    Payload->SetObjectField(TEXT("continuity_source_bindings"),Directed);
    if (Before.LifeState==TEXT("dead") && Before.DeathEventId.IsValid())
    {
        Payload->SetStringField(TEXT("continuity_death_event_id"),Before.DeathEventId.ToString());
        if (Related) Related->AddUnique(Before.DeathEventId);
    }
    return true;
}

namespace
{
bool Check(const IOGWorldStore& Store,const FOGWorldEvent& Event,const FReceiptObject& Payload,FString& Error)
{
    const auto Law=Object(Object(Payload,TEXT("world_state_inputs")),TEXT("existential_continuity"));
    const auto Selected=Object(Law,TEXT("selected_mechanism"));
    if (!Payload->HasField(TEXT("continuity_activation_schema")))
        return !Payload->HasField(TEXT("continuity_roles")) && !Payload->HasField(TEXT("continuity_source_bindings")) &&
            !Payload->HasField(TEXT("continuity_life_id")) && (!Selected || !Selected->HasField(TEXT("subject_id")));
    const bool Regression=Event.EventType==TEXT("individual.regressed");
    const bool Reincarnation=Event.EventType==TEXT("individual.reincarnated");
    const bool Revived=Event.EventType==TEXT("individual.revived");
    if ((!Regression && !Reincarnation && !Revived && Event.EventType!=TEXT("individual.state_changed")) ||
        Event.WorldTick<0 || !Event.PrimaryEntity.IsValid() || !Event.EventId.IsValid() ||
        !Same(Payload,TEXT("continuity_activation_schema"),Schema) || !Selected ||
        !Provenance(Payload,TEXT("rule_id"),UOGIndividualLifecycleRuleDefinition::SystemId()) ||
        !Provenance(Law,TEXT("law_id"),UOGExistentialContinuityDefinition::SystemId())) return false;
    FOGEntityId Actor,SourceId,Mechanism,Life,Incarnation; FString Route,Before;
    if (!Same(Payload,TEXT("entity_id"),Event.PrimaryEntity.ToString()) ||
        !Same(Selected,TEXT("subject_id"),Event.PrimaryEntity.ToString()) ||
        !Id(Payload,TEXT("actor_id"),Actor) || !Mentions(Event,Actor) ||
        !Id(Payload,TEXT("source_event_id"),SourceId) || !Id(Payload,TEXT("continuity_mechanism_id"),Mechanism) ||
        !Mentions(Event,Mechanism) || !Same(Selected,TEXT("mechanism_id"),Mechanism.ToString()) ||
        !Id(Payload,TEXT("continuity_life_id"),Life) || !Same(Selected,TEXT("life_id"),Life.ToString()) ||
        !Id(Selected,TEXT("incarnation_id"),Incarnation) || !Payload->TryGetStringField(TEXT("continuity_route_id"),Route) ||
        !Same(Selected,TEXT("route_id"),Route) || !Same(Selected,TEXT("outcome"),
              Regression?TEXT("regression"):(Reincarnation?TEXT("reincarnation"):TEXT("restore_original"))) ||
        !Payload->TryGetStringField(TEXT("before_life_state"),Before) || Before.IsEmpty() || Before==TEXT("terminal") ||
        !Same(Payload,TEXT("after_life_state"),TEXT("alive"))) return false;
    if (Revived && Before!=TEXT("dead") && Before!=TEXT("existentially_destroyed")) return false;
    if (Event.EventType==TEXT("individual.state_changed") && Before!=TEXT("alive")) return false;

    FOGWorldEvent Source; FReceiptObject SourceJson;
    if (!Earlier(Store,Event,SourceId,Source,Error) || !Mentions(Source,Event.PrimaryEntity) ||
        !Mentions(Source,Actor) || !Read(Source.PayloadJson,SourceJson,Error)) return false;
    if (Payload->HasField(TEXT("continuity_death_event_id")))
    {
        FOGEntityId IdOfDeath; FOGWorldEvent Death;
        if (Before!=TEXT("dead") || !Id(Payload,TEXT("continuity_death_event_id"),IdOfDeath) ||
            !Earlier(Store,Event,IdOfDeath,Death,Error) || Death.PrimaryEntity!=Event.PrimaryEntity ||
            Death.EventType!=TEXT("individual.died")) return false;
    }

    TMap<FString,FOGEntityId> Roles;
    const auto Bound=Object(Payload,TEXT("continuity_roles"));
    const auto Directed=Object(Payload,TEXT("continuity_source_bindings"));
    if (!Bound || !Directed || !RolesOf(Selected,Roles) || Bound->Values.Num()!=Roles.Num()) return false;
    for (const auto& Pair:Roles)
        if (!Same(Bound,*Pair.Key,Pair.Value.ToString()) || !Mentions(Event,Pair.Value)) return false;
    for (const auto& Pair:Directed->Values)
    {
        const auto Actual=Pair.Key==TEXT("mechanism")?Mechanism:Roles.FindRef(Pair.Key);
        FString Path;
        if (!Mentions(Source,Actual) || !Directed->TryGetStringField(Pair.Key,Path) ||
            Participant(Path,Source,SourceJson,Event.PrimaryEntity)!=Actual) return false;
    }
    if (Regression || Reincarnation)
    {
        // A new incarnation continues the same canonical subject. Its own
        // typed archive must point to this exact operation, not a later life.
        const auto Next=StableId(TEXT("individual_incarnation"),Event.EventId.ToString());
        const auto ArchiveId=StableId(TEXT("individual_incarnation_history"),
            Event.PrimaryEntity.ToString()+TEXT(":")+Incarnation.ToString());
        bool Found=false; FReceiptObject Archive; int64 Tick=-1;
        if (!Same(Payload,TEXT("incarnation_before"),Incarnation.ToString()) ||
            !Same(Payload,TEXT("incarnation_after"),Next.ToString()) ||
            !Load(Store,ArchiveId,TEXT("individual_incarnation_history"),Found,Archive,Error) || !Found ||
            !Same(Archive,TEXT("entity_id"),Event.PrimaryEntity.ToString()) ||
            !Same(Archive,TEXT("incarnation_id"),Incarnation.ToString()) ||
            !Same(Archive,TEXT("next_incarnation_id"),Next.ToString()) ||
            !Same(Archive,TEXT("source_event_id"),SourceId.ToString()) ||
            !Same(Archive,TEXT("transition_receipt_id"),Event.EventId.ToString()) ||
            !Integer(Archive,TEXT("ended_world_tick"),Tick,-1) || Tick!=Event.WorldTick) return false;
        const auto Inherited=Object(Object(Object(Archive,TEXT("qualified_inheritance")),
            TEXT("existential_continuity")),TEXT("selected_mechanism"));
        TMap<FString,FOGEntityId> EarlierRoles;
        if (!Same(Inherited,TEXT("route_id"),Route) || !Same(Inherited,TEXT("mechanism_id"),Mechanism.ToString()) ||
            !Same(Inherited,TEXT("life_id"),Life.ToString()) || !Same(Inherited,TEXT("incarnation_id"),Incarnation.ToString()) ||
            !RolesOf(Inherited,EarlierRoles) || EarlierRoles.Num()!=Roles.Num()) return false;
        for (const auto& Pair:Roles) if (EarlierRoles.FindRef(Pair.Key)!=Pair.Value) return false;
    }
    return true;
}
}

bool Verify(const IOGWorldStore& Store,const FOGWorldEvent& Event,const FReceiptObject& Payload,FString& Error)
{
    if (Payload && Check(Store,Event,Payload,Error)) return true;
    if (Error.IsEmpty()) Error=TEXT("The retained continuation cannot be tied to its exact life, route and completed intervention.");
    return false;
}

bool ReopenLatest(const IOGWorldStore& Store,const FOGEntityId& Subject,int64 Updated,const FReceiptObject& Life,FString& Error)
{
    if (!Life->HasField(TEXT("continuity_activation_event_id"))) return true;
    bool Found=false; FOGEntityId IdOfEvent; FOGWorldEvent Event; FReceiptObject Payload;
    if (!Id(Life,TEXT("continuity_activation_event_id"),IdOfEvent) ||
        !Store.TryReadWorldEvent(IdOfEvent,Found,Event,Error) || !Found || Event.EventId!=IdOfEvent ||
        Event.PrimaryEntity!=Subject || Event.WorldTick>Updated || !Read(Event.PayloadJson,Payload,Error) ||
        !Same(Payload,TEXT("continuity_activation_schema"),Schema) || !Verify(Store,Event,Payload,Error))
    { if (Error.IsEmpty()) Error=TEXT("This life no longer has its original continuity activation."); return false; }
    FOGEntityId Current;
    if (!Id(Life,TEXT("incarnation_id"),Current,Life->HasField(TEXT("incarnation_id")))) return false;
    if (!Current.IsValid()) Current=Subject;
    const auto Selected=Object(Object(Object(Payload,TEXT("world_state_inputs")),TEXT("existential_continuity")),TEXT("selected_mechanism"));
    if (Payload->HasField(TEXT("incarnation_after"))?
        !Same(Payload,TEXT("incarnation_after"),Current.ToString()):
        !Same(Selected,TEXT("incarnation_id"),Current.ToString()))
    { Error=TEXT("Retained intervention evidence belongs to a different incarnation."); return false; }
    return true;
}
}
