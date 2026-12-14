#include "World/OGWorldDirectorService.h"
#include "OGDirectorParticipants.h"
#include "World/OGSettlementCharter.h"
#include "Dom/JsonObject.h"
#include "JsonObjectConverter.h"
#include "Misc/SecureHash.h"
#include "Misc/ScopeExit.h"
#include "Runtime/OGReportService.h"
#include "World/OGStrategicOutcomeScope.h"
#include "World/OGTerritoryControlService.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
FString Write(const TSharedPtr<FJsonObject>& Object)
{ FString S; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&S)); return S; }
bool Read(const FString& S,TSharedPtr<FJsonObject>& Object,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(S,Error) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(S),Object) || !Object)
    { if (Error.IsEmpty()) Error=TEXT("Director execution state must be an unambiguous object."); return false; }
    return true;
}
bool Integer(const TSharedPtr<FJsonObject>& O,const TCHAR* K,int64& V,FString& E)
{ FString S; if (O->TryGetStringField(K,S) && LexTryParseString(V,*S) && S==LexToString(V)) return true; E=FString::Printf(TEXT("Director execution requires exact integer %s."),K); return false; }
void SetInteger(const TSharedPtr<FJsonObject>& O,const TCHAR* K,int64 V) { O->SetStringField(K,LexToString(V)); }
FOGEntityId Id(const FString& S) { FGuid G; return FGuid::Parse(S,G)?FOGEntityId(G):FOGEntityId(); }
FOGEntityId ObjectId(const TSharedPtr<FJsonObject>& O,const TCHAR* K) { FString S; O->TryGetStringField(K,S); return Id(S); }
FOGEntityId Stable(const FString& Text)
{
    FTCHARToUTF8 Bytes(*Text); FMD5 Hash; Hash.Update(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length()); uint8 Digest[16]; Hash.Final(Digest);
    auto Word=[&](int32 I) { return uint32(Digest[I])<<24 | uint32(Digest[I+1])<<16 | uint32(Digest[I+2])<<8 | uint32(Digest[I+3]); };
    return FOGEntityId(FGuid(Word(0),Word(4),Word(8),Word(12)));
}
int64 Seed(const FOGEntityId& Candidate,int64 Ordinal)
{ const auto H=Stable(Candidate.ToString()+TEXT(":")+LexToString(Ordinal)); return static_cast<int64>((uint64(H.Value.A)<<32 | H.Value.B)&uint64(MAX_int64)); }
bool ReadEntity(IOGWorldStore& Store,const FOGEntityId& Entity,FName Required,bool& Found,TSharedPtr<FJsonObject>& State,FString& Error)
{
    FName Kind; FString Json; int64 Revision=0;
    if (!Store.TryReadEntity(Entity,Found,Kind,Json,Revision,Error)) return false;
    if (!Found) { State=MakeShared<FJsonObject>(); return true; }
    if (Kind!=Required) { Error=TEXT("Director lifecycle identity belongs to another canonical entity kind."); return false; }
    return Read(Json,State,Error);
}
// Merge authored identities and live-kind pages in the original stable
// UUID order. Static + discovered overlap must never generate two attempts.
bool VisitDirectorScopes(IOGWorldStore& Store,const UOGWorldStrategicEventDefinition& Definition,
    TFunctionRef<bool(const FOGEntityId&)> Visit,FString& Error)
{
    auto Kind=Definition.ScopeEntityKind;
    TArray<FOGEntityId> Named=Definition.ScopeEntityIds;
    // The following internal kinds can grow during scheduling itself. Keep
    // their previous snapshot-at-entry semantics rather than walking new rows.
    if (Kind==TEXT("director_candidate") || Kind==TEXT("director_event_instance") || Kind==TEXT("world_director_schedule"))
    {
        TArray<FOGEntityId> Snapshot;
        if (!Store.ListEntityIdsByKind(Kind,Snapshot,Error)) return false;
        Named.Append(Snapshot); Kind=NAME_None;
    }
    Named.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    FOGEntityId After,Last; int32 Index=0;
    auto Once=[&](const FOGEntityId& IdOfScope)
    {
        if (!IdOfScope.IsValid()) { Error=TEXT("Invalid Director scope identity."); return false; }
        if (Last==IdOfScope) return true;
        Last=IdOfScope;
        return Visit(IdOfScope);
    };
    while (!Kind.IsNone())
    {
        TArray<FOGEntityId> Page; FOGEntityId Next;
        if (!Store.ListEntityIdsByKindPage(Kind,After,128,Page,Next,Error)) return false;
        for (const auto& Discovered:Page)
        {
            while (Named.IsValidIndex(Index) && Named[Index].ToString()<=Discovered.ToString())
                if (!Once(Named[Index++])) return false;
            if (!Once(Discovered)) return false;
        }
        if (!Next.IsValid()) break;
        if (Page.IsEmpty() || Page.Last()!=Next || (After.IsValid() && Next.ToString()<=After.ToString()))
        { Error=TEXT("Director scope cursor failed to advance."); return false; }
        After=Next;
    }
    while (Named.IsValidIndex(Index)) if (!Once(Named[Index++])) return false;
    return true;
}

bool ContextFor(IOGWorldStore& Store,const FOGEntityId& Scope,int64 Tick,FOGStrategicRuleContext& C,FString& Error)
{
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!Store.TryReadEntity(Scope,Found,Kind,Json,Revision,Error)) return false;
    if (!Found) { Error=TEXT("Director scope no longer exists."); return false; }
    C.ActorId=Scope; C.SubjectId=Scope; C.WorldTick=Tick;
    if (!Read(Json,C.Facts,Error)) return false;
    C.Evidence=MakeShared<FJsonObject>(); SetInteger(C.Evidence,TEXT("scope_revision"),Revision);
    C.Evidence->SetStringField(TEXT("scope_id"),Scope.ToString()); SetInteger(C.Evidence,TEXT("world_tick"),Tick);
    C.Evidence->SetObjectField(TEXT("scope_state"),C.Facts);
    FOGWorldPresenceRecord Presence; bool Present=false;
    if (!Store.TryReadWorldPresence(Scope,Present,Presence,Error)) return false;
    if (Present && Presence.UpdatedWorldTick<=Tick) C.LocationId=Presence.LocationId;
    bool TerritoryFound=false; FOGTerritoryRecord Territory;
    if (!Store.TryReadTerritory(Scope,TerritoryFound,Territory,Error)) return false;
    if (TerritoryFound)
    {
        C.TerritoryId=Scope; C.LocationId=Territory.RootLocationId;
        FOGTerritoryEffectiveControlResult Control;
        if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(Scope,Tick,Control,Error)) return false;
        if (Control.EffectiveRulerIds.Num()==1) C.ActorId=Control.EffectiveRulerIds[0];
        TArray<TSharedPtr<FJsonValue>> Rulers;
        for (const auto& Ruler:Control.EffectiveRulerIds) Rulers.Add(MakeShared<FJsonValueString>(Ruler.ToString()));
        C.Facts->SetArrayField(TEXT("effective_rulers"),Rulers);
        C.Facts->SetBoolField(TEXT("contested"),Control.bContested);
    }
    bool FactionFound=false; FOGFactionRecord Faction;
    if (!Store.TryReadFaction(Scope,FactionFound,Faction,Error)) return false;
    if (FactionFound && Faction.LeaderRulerId.IsValid()) C.ActorId=Faction.LeaderRulerId;
    return true;
}
bool ReceiptEffects(FName Kind)
{ return Kind==TEXT("territorial_outcomes") || Kind==TEXT("facility_outcomes") || Kind==TEXT("geography_outcomes") || Kind==TEXT("individual_origins") || Kind==TEXT("individual_origin"); }
FString ReceiptField(FName Kind)
{ return Kind==TEXT("individual_origin")?FString(TEXT("individual_origins")):Kind.ToString(); }
bool EffectRows(const FOGWorldStrategicEventEffect& Effect,const FOGStrategicRuleContext& C,
    TArray<TSharedPtr<FJsonValue>>& Out,FString& Error)
{
    TSharedPtr<FJsonObject> P; if (!Read(Effect.PayloadJson,P,Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr; TArray<TSharedPtr<FJsonValue>> One;
    if (Effect.Kind==TEXT("individual_origin")) { One.Add(MakeShared<FJsonValueObject>(P)); Rows=&One; }
    else if (!P->TryGetArrayField(TEXT("outcomes"),Rows))
    { Error=TEXT("Receipt-backed strategic effects require their authored outcome array."); return false; }
    FString Text; FJsonSerializer::Serialize(*Rows,TJsonWriterFactory<>::Create(&Text));
    return FOGStrategicOutcomeScope::ResolveArray(Text,C,Out,Error);
}
TSharedPtr<FJsonObject> PhaseSourceProjection(const FOGWorldStrategicEventPhase& Phase,const FOGStrategicRuleContext& C)
{
    auto Source=MakeShared<FJsonObject>(); Source->SetStringField(TEXT("phase_id"),Phase.PhaseId.ToString());
    Source->SetStringField(TEXT("summary"),Phase.Summary.ToString()); Source->SetStringField(TEXT("actor_id"),C.ActorId.ToString());
    Source->SetStringField(TEXT("subject_id"),C.SubjectId.ToString()); Source->SetStringField(TEXT("target_id"),C.TargetId.ToString());
    Source->SetStringField(TEXT("location_id"),C.LocationId.ToString()); Source->SetObjectField(TEXT("world_state_inputs"),C.Evidence?C.Evidence:MakeShared<FJsonObject>());
    OGDirectorParticipants::Project(C,Source);
    return Source;
}
bool PhaseConsequences(IOGWorldStore& Store,const FOGWorldStrategicEventPhase& Phase,
    const FOGStrategicRuleContext& C,const FOGEntityId& Instance,int64 LockedAt,const TSharedPtr<FJsonObject>& Provenance,FString& Error)
{
    TSet<FOGEntityId> Affected;
    if (Phase.RequestedIrreversibleLossBps>0 || Phase.bProtectedCatastrophicCollapse) Affected.Add(C.ActorId);
    for (const auto& Effect:Phase.Effects)
    {
        if (ReceiptEffects(Effect.Kind))
        {
            TArray<TSharedPtr<FJsonValue>> Rows;
            if (!EffectRows(Effect,C,Rows,Error) || !FOGStrategicOutcomeScope::CollectSovereigns(Store,Rows,C.WorldTick,Affected,Error)) return false;
        }
        else if (Effect.Kind==TEXT("core_outcome") || Effect.Kind==TEXT("resource_transfer") || Effect.Kind==TEXT("project_interrupt"))
        {
            TSharedPtr<FJsonObject> P; if (!Read(Effect.PayloadJson,P,Error)) return false;
            const TCHAR* Key=Effect.Kind==TEXT("core_outcome")?TEXT("core_id"):Effect.Kind==TEXT("resource_transfer")?TEXT("from"):TEXT("project_id");
            FString Binding; if (!P->TryGetStringField(Key,Binding)) return false;
            const auto Subject=FOGStrategicRuleExecution::ResolveEntity(Binding.StartsWith(TEXT("$"))?Binding.Mid(1):Binding,C);
            if (!Subject.IsValid()) { Error=TEXT("A strategic consequence has no canonical affected subject."); return false; }
            if (Effect.Kind==TEXT("core_outcome"))
            {
                bool Found=false; FOGDomainCoreRecord Core;
                if (!Store.TryReadDomainCore(Subject,Found,Core,Error)) return false;
                if (Found && Core.ControllerRulerId.IsValid()) Affected.Add(Core.ControllerRulerId);
            }
            else if (Effect.Kind==TEXT("project_interrupt"))
            {
                bool Found=false; FOGProjectRecord Project;
                if (!Store.TryReadProject(Subject,Found,Project,Error)) return false;
                if (Found && Project.OwnerEntityId.IsValid()) Affected.Add(Project.OwnerEntityId);
            }
            else Affected.Add(Subject);
        }
    }
    TArray<FOGEntityId> Ordered=Affected.Array(); Ordered.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Sovereign:Ordered)
    {
        if (!Sovereign.IsValid()) continue;
        bool Found=false; FOGOfflineSimulationStateRecord Boundary;
        if (!Store.TryReadOfflineSimulationState(Sovereign,Found,Boundary,Error)) return false;
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("scope_id"),Sovereign.ToString());
        Row->SetNumberField(TEXT("requested_loss_bps"),Phase.RequestedIrreversibleLossBps);
        Row->SetNumberField(TEXT("maximum_loss_bps"),Phase.MaximumOfflineLossBps);
        Row->SetBoolField(TEXT("protected_collapse"),Phase.bProtectedCatastrophicCollapse);
        Row->SetBoolField(TEXT("causally_locked"),LockedAt>=0 && Found && LockedAt<=Boundary.LastActiveWorldTick);
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    auto Source=PhaseSourceProjection(Phase,C);
    for (const auto& Effect:Phase.Effects)
        if (ReceiptEffects(Effect.Kind))
        {
            TArray<TSharedPtr<FJsonValue>> Values,Combined;
            if (!EffectRows(Effect,C,Values,Error)) return false;
            const TArray<TSharedPtr<FJsonValue>>* Previous=nullptr;
            if (Source->TryGetArrayField(ReceiptField(Effect.Kind),Previous)) Combined=*Previous;
            Combined.Append(Values); Source->SetArrayField(ReceiptField(Effect.Kind),Combined);
        }
    if (!FOGStrategicOutcomeScope::CollectEffectConsequences(Store,Phase.Effects,C,Instance,Source,
        Phase.RequestedIrreversibleLossBps,Phase.MaximumOfflineLossBps,Phase.bProtectedCatastrophicCollapse,Rows,Error,C.PackageHost)) return false;
    Provenance->SetArrayField(TEXT("consequence_scopes"),Rows);
    return true;
}
bool PhaseAt(const TSharedPtr<FJsonObject>& State,int64 Index,FOGWorldStrategicEventPhase& Phase,FString& Error)
{
    const TArray<TSharedPtr<FJsonValue>>* Phases=nullptr;
    if (!State->TryGetArrayField(TEXT("phases"),Phases) || Index<0 || Index>=Phases->Num() ||
        !(*Phases)[Index] || (*Phases)[Index]->Type!=EJson::Object ||
        !FJsonObjectConverter::JsonObjectToUStruct((*Phases)[Index]->AsObject().ToSharedRef(),FOGWorldStrategicEventPhase::StaticStruct(),&Phase,0,0))
    { Error=TEXT("Director event lost its exact authored phase snapshot."); return false; }
    const auto Object=(*Phases)[Index]->AsObject();
    if (!Integer(Object,TEXT("delay_world_ticks_exact"),Phase.DelayWorldTicks,Error) ||
        !Integer(Object,TEXT("retry_world_ticks_exact"),Phase.RetryWorldTicks,Error)) return false;
    return true;
}
FString DirectorAttemptOutcome(const FOGEntityId& Instance,const TSharedPtr<FJsonObject>& State)
{
    // Clock completion is itself journaled and may become an input to
    // other services. Keep unreached phases and private rule inputs solely
    // on the retained instance and its internal decision evidence.
    auto Receipt=MakeShared<FJsonObject>();
    Receipt->SetStringField(TEXT("instance_id"),Instance.ToString());
    for (const TCHAR* Field:{TEXT("status"),TEXT("phase_state"),TEXT("last_event_id"),TEXT("effects_applied"),
        TEXT("failure_reason"),TEXT("phase_attempt"),TEXT("phase_index"),TEXT("completed_tick"),TEXT("updated_tick")})
        if (const auto* Value=State->Values.Find(Field)) Receipt->SetField(Field,*Value);
    return Write(Receipt);
}
bool SchedulePhase(IOGWorldStore& Store,const FOGEntityId& Instance,const TSharedPtr<FJsonObject>& State,
    const TSharedPtr<FJsonObject>& Selection,int64 Tick,int64 Due,const FOGWorldStrategicEventPhase& Phase,bool bOffline,const FOGStrategicScheduleSink& Sink,FString& Error)
{
    if (Due<Tick) { Error=TEXT("Director phase cannot be scheduled before its causal predecessor."); return false; }
    FOGStrategicScheduleSpec S; S.SubjectId=Instance; S.OwnerId=ObjectId(State,TEXT("owner_id")); S.Kind=TEXT("director_event");
    S.Tick=Tick; S.Earliest=S.PreferredStart=S.PreferredEnd=S.Latest=Due;
    S.ContentId=FOGContentId(TEXT("world_runtime:director_phase/")+Instance.ToString()+TEXT("/")+State->GetStringField(TEXT("phase_index"))+TEXT("/")+LexToString(Due));
    S.RequestedLossBps=Phase.RequestedIrreversibleLossBps; S.MaximumLossBps=Phase.MaximumOfflineLossBps; S.bProtectedCollapse=Phase.bProtectedCatastrophicCollapse;
    // Causal locking is proven at execution against the retained active-session boundary, never assumed from a template flag.
    FOGStrategicRuleContext C;
    if (!ContextFor(Store,ObjectId(State,TEXT("scope_id")),Tick,C,Error)) return false;
    C.Bindings.Add(TEXT("event"),Instance);
    bool Ready=false; int64 Index=-1;
    if (!Integer(State,TEXT("phase_index"),Index,Error) ||
        !OGDirectorParticipants::Recheck(Store,Selection,Index==0,C,Ready,Error)) return false;
    if (!Ready) { S.RequestedLossBps=0; S.bProtectedCollapse=false; }
    FOGStrategicRuleContext CauseContext=C; CauseContext.Evidence=MakeShared<FJsonObject>();
    bool Locked=false;
    if (Ready && !FOGStrategicRuleExecution::Evaluate(Store,Phase.CausallyLockedPredicateJson,CauseContext,Locked,Error)) return false;
    Locked &= !CauseContext.Evidence->Values.IsEmpty();
    C.Evidence->SetObjectField(TEXT("causal_evidence"),CauseContext.Evidence);
    bool HasBoundary=false; FOGOfflineSimulationStateRecord Boundary;
    if (!Store.TryReadOfflineSimulationState(S.OwnerId,HasBoundary,Boundary,Error)) return false;
    int64 LockedAt=-1;
    FString LockPhase; State->TryGetStringField(TEXT("causally_locked_phase"),LockPhase);
    if (Locked && LockPhase==Phase.PhaseId.ToString() && State->HasField(TEXT("causally_locked_at")))
    { if (!Integer(State,TEXT("causally_locked_at"),LockedAt,Error)) return false; }
    else if (Locked && !bOffline)
    {
        LockedAt=Tick; SetInteger(State,TEXT("causally_locked_at"),Tick);
        State->SetStringField(TEXT("causally_locked_phase"),Phase.PhaseId.ToString());
    }
    else { State->RemoveField(TEXT("causally_locked_at")); State->RemoveField(TEXT("causally_locked_phase")); }
    S.bCausallyLocked=Locked && LockedAt>=0 && HasBoundary && LockedAt<=Boundary.LastActiveWorldTick;
    auto Provenance=MakeShared<FJsonObject>();
    Provenance->SetStringField(TEXT("audit_reason"),TEXT("Advance the next authored phase of a persistent canonical strategic event."));
    Provenance->SetObjectField(TEXT("world_state_inputs"),C.Evidence);
    const TSharedPtr<FJsonObject>* Sources=nullptr;
    if (!State->TryGetObjectField(TEXT("provenance"),Sources)) { Error=TEXT("Director event has no retained definition provenance."); return false; }
    const TSharedPtr<FJsonObject>* Versions=nullptr;
    if (!(*Sources)->TryGetObjectField(TEXT("package_versions"),Versions)) return false;
    Provenance->SetObjectField(TEXT("package_versions"),*Versions);
    Provenance->SetObjectField(TEXT("source_provenance"),*Sources);
    if (LockedAt>=0) SetInteger(Provenance,TEXT("causally_locked_at_world_tick"),LockedAt);
    if (Ready && !PhaseConsequences(Store,Phase,C,Instance,Locked?LockedAt:-1,Provenance,Error)) return false;
    S.ProvenanceJson=Write(Provenance);
    FOGWorldDirectorScheduleRecord Scheduled;
    if (!Sink(S,Scheduled,Error)) return false;
    State->SetStringField(TEXT("schedule_id"),Scheduled.ScheduleId.ToString());
    SetInteger(State,TEXT("next_due_tick"),Due); return true;
}
}

void UOGWorldStrategicEventDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out); Out.Append(Participants);
    for (const auto& Phase:Phases) for (const auto& Effect:Phase.Effects)
        if (Effect.Kind==TEXT("world_construction") || Effect.Kind==TEXT("world_surface_alteration") ||
            Effect.Kind==TEXT("civilization_development") || Effect.Kind==TEXT("ecology_population"))
        {
            TSharedPtr<FJsonObject> Payload; FString Error,Definition;
            if (Read(Effect.PayloadJson,Payload,Error) && Payload->TryGetStringField(TEXT("definition_id"),Definition))
            {
                FOGDefinitionReference Ref;
                Ref.System=Effect.Kind==TEXT("ecology_population")?FName(TEXT("ecology_harvest")):Effect.Kind;
                Ref.Id=FOGContentId(Definition); Out.Add(Ref);
                if (Effect.Kind==TEXT("ecology_population") && Payload->TryGetStringField(TEXT("predator_definition_id"),Definition))
                { Ref.Id=FOGContentId(Definition); Out.Add(Ref); }
            }
        }
}
bool UOGWorldStrategicEventDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    OGDirectorParticipants::FPlan Participation;
    if (System!=DefinitionSystem() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        (ScopeEntityKind.IsNone() && ScopeEntityIds.IsEmpty()) || EarliestStartDelay<0 ||
        PreferredStartDelay<EarliestStartDelay || PreferredEndDelay<PreferredStartDelay || LatestStartDelay<PreferredEndDelay ||
        EligibilityRecheckWorldTicks<0 || (bRepeatable && CooldownWorldTicks<=0) || Phases.IsEmpty() ||
        (TemplateId.IsValid() && Participants.IsEmpty()) || !OGDirectorParticipants::ReadPlan(*this,Participation,Error))
    { if (Error.IsEmpty()) Error=TEXT("World event requires a sourced scope, bounded authored window, phases and valid recurrence."); return false; }
    TSet<FName> Names;
    for (const auto& Phase:Phases)
    {
        if (Phase.PhaseId.IsNone() || Names.Contains(Phase.PhaseId) || Phase.DelayWorldTicks<0 ||
            ((Phase.bWaitForEligibility || Phase.bWaitForEffects) && Phase.RetryWorldTicks<=0) || Phase.ReportPriority<0 ||
            Phase.RequestedIrreversibleLossBps<0 || Phase.RequestedIrreversibleLossBps>10000 ||
            Phase.MaximumOfflineLossBps<0 || Phase.MaximumOfflineLossBps>10000 ||
            !FOGStrategicRuleExecution::ValidatePredicate(Phase.EligibilityJson,Error) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Phase.CausallyLockedPredicateJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("World event phase has invalid conditions, timing or consequence assessment."); return false; }
        Names.Add(Phase.PhaseId);
        for (const auto& Effect:Phase.Effects)
        {
            const TSet<FName> Allowed={TEXT("resource_transfer"),TEXT("territorial_outcomes"),TEXT("facility_outcomes"),TEXT("geography_outcomes"),TEXT("core_outcome"),TEXT("project"),TEXT("project_interrupt"),TEXT("military_operation"),TEXT("shipment"),TEXT("dispatch"),TEXT("faction_relation"),TEXT("knowledge"),TEXT("world_state"),
                TEXT("individual_origin"),TEXT("individual_origins"),TEXT("individual_rule"),TEXT("relationship_rule"),TEXT("individual_autonomy"),TEXT("knowledge_observe"),TEXT("knowledge_profile"),TEXT("knowledge_communicate"),TEXT("memory_operation"),TEXT("exploration_action"),TEXT("world_construction"),TEXT("world_surface_alteration"),TEXT("civilization_development"),TEXT("ecology_population"),TEXT("object_action"),TEXT("object_work"),TEXT("acquisition")};
            TSharedPtr<FJsonObject> Payload;
            if (!Allowed.Contains(Effect.Kind) || !Read(Effect.PayloadJson,Payload,Error))
            { if (Error.IsEmpty()) Error=TEXT("World event effect has no canonical gameplay executor."); return false; }
            if (Effect.Kind==TEXT("world_construction"))
            {
                FString Definition,Parent,Reality,Time,SeedText; int64 Seed=-1;
                if (!Payload->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid() ||
                    !Payload->TryGetStringField(TEXT("parent_location_id"),Parent) || Parent.IsEmpty() ||
                    !Payload->TryGetStringField(TEXT("reality_id"),Reality) || Reality.IsEmpty() ||
                    !Payload->TryGetStringField(TEXT("time_domain_id"),Time) || Time.IsEmpty() ||
                    !Payload->TryGetStringField(TEXT("seed"),SeedText) || !LexTryParseString(Seed,*SeedText) || Seed<0 || SeedText!=LexToString(Seed))
                { Error=TEXT("World construction needs its exact source, canonical parent/Reality/time bindings and nonnegative exact seed."); return false; }
            }
            if (Effect.Kind==TEXT("ecology_population"))
            {
                FString Definition,Original,Operation;
                if (!Payload->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid() ||
                    !Payload->TryGetStringField(TEXT("source_id"),Original) || !Original.StartsWith(TEXT("ecology:"),ESearchCase::CaseSensitive) ||
                    !FOGContentId(Original).IsValid() || !Payload->TryGetStringField(TEXT("operation"),Operation))
                { Error=TEXT("Population effect needs an exact installed definition and source identity."); return false; }
                if (Operation==TEXT("establish"))
                {
                    bool Occupied=false;
                    if (!Payload->TryGetBoolField(TEXT("initial_occupied"),Occupied))
                    { Error=TEXT("Population establishment must explicitly state initial occupancy."); return false; }
                }
                else if (Operation==TEXT("predation"))
                {
                    FString Predator,PredatorDefinition,Requirements,HabitatScope;
                    if (Payload->HasField(TEXT("habitat_scope")) &&
                        (!Payload->TryGetStringField(TEXT("habitat_scope"),HabitatScope) ||
                        (HabitatScope!=TEXT("same_location") && HabitatScope!=TEXT("shared_parent"))))
                    { Error=TEXT("Predation habitat scope must name an exact Location or an actual shared parent."); return false; }
                    if (!Payload->TryGetStringField(TEXT("predator_source_id"),Predator) || Predator==Original ||
                        !Predator.StartsWith(TEXT("ecology:"),ESearchCase::CaseSensitive) || !FOGContentId(Predator).IsValid() ||
                        !Payload->TryGetStringField(TEXT("predator_definition_id"),PredatorDefinition) ||
                        !FOGContentId(PredatorDefinition).IsValid() ||
                        !Payload->TryGetStringField(TEXT("requirements_json"),Requirements) ||
                        !FOGStrategicRuleExecution::ValidatePredicate(Requirements,Error))
                    { if (Error.IsEmpty()) Error=TEXT("Predation needs a distinct exact predator and source-authored eligibility."); return false; }
                }
                else { Error=TEXT("Unknown ecology population operation."); return false; }
            }
            if (Effect.Kind==TEXT("civilization_development"))
            {
                FString Definition,Civilization,Territory;
                if (!Payload->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid() ||
                    !Payload->TryGetStringField(TEXT("civilization_id"),Civilization) || Civilization.IsEmpty() ||
                    !Payload->TryGetStringField(TEXT("territory_id"),Territory) || Territory.IsEmpty())
                { Error=TEXT("Civilization formation requires its canonical source and entity bindings."); return false; }
                if (!OGSettlementCharter::ValidateSelectors(Payload,Error)) return false;
                if (Payload->HasField(TEXT("settlement_roles")))
                {
                    const TSharedPtr<FJsonObject>* Roles=nullptr;
                    if (!Payload->TryGetObjectField(TEXT("settlement_roles"),Roles) || !Roles || !*Roles) return false;
                    TSet<FName> Seen;
                    for (const auto& Pair:(*Roles)->Values)
                    {
                        const FName Role(*Pair.Key); FString Operand;
                        if (Role.IsNone() || Seen.Contains(Role) || !Pair.Value || !Pair.Value->TryGetString(Operand) || Operand.IsEmpty())
                        { Error=TEXT("Settlement role operands must be distinct named canonical references."); return false; }
                        Seen.Add(Role);
                    }
                }
            }
            if (Effect.Kind==TEXT("world_surface_alteration"))
            {
                FString Definition,Construction,Location;
                if (!Payload->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid() ||
                    !Payload->TryGetStringField(TEXT("construction_id"),Construction) || Construction.IsEmpty() ||
                    !Payload->TryGetStringField(TEXT("location_id"),Location) || Location.IsEmpty())
                { Error=TEXT("Terrain alteration requires a real construction, Location and sourced geometric operation."); return false; }
            }
            if (Effect.Kind==TEXT("territorial_outcomes") || Effect.Kind==TEXT("facility_outcomes"))
            {
                const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
                if (!Payload->TryGetArrayField(TEXT("outcomes"),Rows)) { Error=TEXT("Strategic consequences need an explicit outcome array."); return false; }
                FString Json; FJsonSerializer::Serialize(*Rows,TJsonWriterFactory<>::Create(&Json));
                bool Destructive=false;
                if (!FOGStrategicOutcomeScope::HasDestructiveOutcome(Json,Destructive,Error)) return false;
                if (Destructive && Phase.RequestedIrreversibleLossBps<=0)
                { Error=TEXT("Destructive event outcomes require an authored sovereign loss assessment."); return false; }
            }
        }
    }
    return true;
}

bool FOGWorldDirectorService::DiscoverStrategicEvents(int64 Tick,FOGOptionalPackageHost* Host,
    const FOGStrategicScheduleSink& Sink,FString& Error,bool bOffline)
{
    if (Tick<0 || !Store.IsWriteTransactionActive() || !Sink) { Error=TEXT("Director selection requires the owning strategic transaction."); return false; }
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) return true;
    TArray<UDataAsset*> Assets; Library->List(UOGWorldStrategicEventDefinition::DefinitionSystem(),UOGWorldStrategicEventDefinition::StaticClass(),Assets);
    Assets.Sort([](const UDataAsset& A,const UDataAsset& B){return CastChecked<UOGWorldStrategicEventDefinition>(&A)->DefinitionId.ToString()<CastChecked<UOGWorldStrategicEventDefinition>(&B)->DefinitionId.ToString();});
    for (auto* Asset:Assets)
    {
        auto* D=CastChecked<UOGWorldStrategicEventDefinition>(Asset);
        OGDirectorParticipants::FPlan Participation;
        if (!D->ValidateDefinition(Error) || !OGDirectorParticipants::ReadPlan(*D,Participation,Error)) return false;
        if (!VisitDirectorScopes(Store,*D,[&](const FOGEntityId& Scope)
        {
            const FOGEntityId Candidate=Stable(TEXT("world_director_candidate:")+D->DefinitionId.ToString()+TEXT(":")+Scope.ToString());
            bool Found=false; TSharedPtr<FJsonObject> State;
            if (!ReadEntity(Store,Candidate,TEXT("director_candidate"),Found,State,Error)) return false;
            int64 Ordinal=0,NextCheck=0,LastComplete=-1;
            if (Found)
            {
                if (!Integer(State,TEXT("ordinal"),Ordinal,Error) || !Integer(State,TEXT("next_check_tick"),NextCheck,Error) || !Integer(State,TEXT("last_complete_tick"),LastComplete,Error)) return false;
                const FOGEntityId Active=ObjectId(State,TEXT("instance_id"));
                if (Active.IsValid())
                {
                    bool HasInstance=false; TSharedPtr<FJsonObject> Instance;
                    if (!ReadEntity(Store,Active,TEXT("director_event_instance"),HasInstance,Instance,Error) || !HasInstance) return false;
                    FString Status; Instance->TryGetStringField(TEXT("status"),Status);
                    if (Status!=TEXT("completed") && Status!=TEXT("cancelled") && Status!=TEXT("failed")) return true;
                    if (!Integer(Instance,TEXT("completed_tick"),LastComplete,Error)) return false;
                    State->RemoveField(TEXT("instance_id")); SetInteger(State,TEXT("last_complete_tick"),LastComplete);
                    if (!Store.UpsertEntity(Candidate,TEXT("director_candidate"),Tick,Write(State),Error)) return false;
                }
                if ((!D->bRepeatable && LastComplete>=0) || Tick<NextCheck) return true;
            }
            else
            {
                State->SetStringField(TEXT("definition_id"),D->DefinitionId.ToString()); State->SetStringField(TEXT("scope_id"),Scope.ToString());
                SetInteger(State,TEXT("ordinal"),0); SetInteger(State,TEXT("last_complete_tick"),-1);
            }
            FOGStrategicRuleContext C;
            if (!ContextFor(Store,Scope,Tick,C,Error)) return false;
            C.PackageHost=Host;
            if (Ordinal<0 || NextCheck<0 || LastComplete< -1 || LastComplete>Tick)
            { Error=TEXT("Director candidate has invalid retained chronology."); return false; }
            const auto DecisionSeed=Seed(Candidate,Ordinal);
            const auto InstanceId=Stable(Candidate.ToString()+TEXT(":instance:")+LexToString(Ordinal));
            bool Eligible=false; TSharedPtr<FJsonObject> Selection;
            int64 CooldownEnd=0;
            if (LastComplete>=0)
            { if (D->CooldownWorldTicks>MAX_int64-LastComplete) { Error=TEXT("Director recurrence exceeds canonical time."); return false; } CooldownEnd=LastComplete+D->CooldownWorldTicks; }
            if (Tick>=CooldownEnd && !OGDirectorParticipants::Select(Store,Participation,DecisionSeed,C,Eligible,Selection,Error)) return false;
            if (!Eligible || Tick<CooldownEnd)
            {
                NextCheck=Tick<CooldownEnd?CooldownEnd:0;
                if (!NextCheck && D->EligibilityRecheckWorldTicks>0)
                { if (D->EligibilityRecheckWorldTicks>MAX_int64-Tick) return false; NextCheck=Tick+D->EligibilityRecheckWorldTicks; }
                SetInteger(State,TEXT("next_check_tick"),NextCheck); State->SetStringField(TEXT("owner_id"),C.ActorId.ToString());
                if (NextCheck>Tick)
                {
                    FOGStrategicScheduleSpec S; S.SubjectId=Candidate; S.OwnerId=C.ActorId; S.Kind=TEXT("director_reconsider");
                    S.Tick=Tick; S.Earliest=S.PreferredStart=S.PreferredEnd=S.Latest=NextCheck;
                    S.ContentId=FOGContentId(TEXT("world_runtime:director_check/")+Candidate.ToString()+TEXT("/")+LexToString(NextCheck));
                    auto P=MakeShared<FJsonObject>(); P->SetStringField(TEXT("audit_reason"),TEXT("Re-evaluate an authored eligibility or cooldown boundary."));
                    P->SetObjectField(TEXT("world_state_inputs"),C.Evidence); P->SetObjectField(TEXT("package_versions"),MakeShared<FJsonObject>()); S.ProvenanceJson=Write(P);
                    FOGWorldDirectorScheduleRecord Schedule; if (!Sink(S,Schedule,Error)) return false;
                }
                if (!Store.UpsertEntity(Candidate,TEXT("director_candidate"),Tick,Write(State),Error)) return false;
                return true;
            }
            if (D->LatestStartDelay>MAX_int64-Tick || Ordinal==MAX_int64) { Error=TEXT("Director authored schedule exceeds canonical range."); return false; }
            TSharedPtr<FJsonObject> Provenance;
            if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*D,Host,Provenance,Error)) return false;
            Provenance->SetStringField(TEXT("audit_reason"),TEXT("Canonical state satisfies an installed strategic event template."));
            Provenance->SetObjectField(TEXT("world_state_inputs"),C.Evidence);
            Provenance->SetStringField(TEXT("original_source"),D->OriginalSourceReference);
            TArray<TSharedPtr<FJsonValue>> Participants;
            for (const auto& P:D->Participants) Participants.Add(MakeShared<FJsonValueString>(P.Id.ToString()));
            Provenance->SetArrayField(TEXT("participating_content_ids"),Participants);
            if (Selection) Provenance->SetObjectField(TEXT("participant_selection"),Selection);
            C.Bindings.Add(TEXT("event"),InstanceId);
            auto Instance=MakeShared<FJsonObject>();
            Instance->SetStringField(TEXT("definition_id"),D->DefinitionId.ToString()); Instance->SetStringField(TEXT("scope_id"),Scope.ToString());
            Instance->SetStringField(TEXT("owner_id"),C.ActorId.ToString()); Instance->SetStringField(TEXT("status"),TEXT("pending"));
            Instance->SetObjectField(TEXT("provenance"),Provenance); SetInteger(Instance,TEXT("phase_index"),-1); SetInteger(Instance,TEXT("created_tick"),Tick);
            SetInteger(Instance,TEXT("phase_attempt"),0); Instance->SetBoolField(TEXT("effects_applied"),false);
            TArray<TSharedPtr<FJsonValue>> PhaseData;
            for (const auto& Phase:D->Phases)
            {
                auto P=MakeShared<FJsonObject>();
                if (!FJsonObjectConverter::UStructToJsonObject(FOGWorldStrategicEventPhase::StaticStruct(),&Phase,P.ToSharedRef(),0,0)) return false;
                SetInteger(P,TEXT("delay_world_ticks_exact"),Phase.DelayWorldTicks);
                SetInteger(P,TEXT("retry_world_ticks_exact"),Phase.RetryWorldTicks);
                PhaseData.Add(MakeShared<FJsonValueObject>(P));
            }
            Instance->SetArrayField(TEXT("phases"),PhaseData);
            FOGStrategicScheduleSpec S; S.SubjectId=InstanceId; S.OwnerId=C.ActorId; S.Kind=TEXT("director_event"); S.Tick=Tick;
            S.Earliest=Tick+D->EarliestStartDelay; S.PreferredStart=Tick+D->PreferredStartDelay; S.PreferredEnd=Tick+D->PreferredEndDelay; S.Latest=Tick+D->LatestStartDelay;
            // The timer is not an entitlement to reveal content: present
            // participants may cease to qualify before the event takes place.
            S.ContentId=Selection?FOGContentId(TEXT("world_runtime:director_composition/")+InstanceId.ToString()):
                (D->ReleaseContentId.IsValid()?D->ReleaseContentId:D->DefinitionId);
            S.TemplateId=D->TemplateId; S.Seed=DecisionSeed;
            S.RequestedLossBps=D->Phases[0].DelayWorldTicks==0?D->Phases[0].RequestedIrreversibleLossBps:0;
            S.MaximumLossBps=D->Phases[0].MaximumOfflineLossBps; S.bProtectedCollapse=D->Phases[0].DelayWorldTicks==0 && D->Phases[0].bProtectedCatastrophicCollapse;
            int64 LockedAt=-1;
            if (!bOffline)
            {
                FOGStrategicRuleContext CauseContext=C; CauseContext.Evidence=MakeShared<FJsonObject>();
                bool Locked=false;
                if (!FOGStrategicRuleExecution::Evaluate(Store,D->Phases[0].CausallyLockedPredicateJson,CauseContext,Locked,Error)) return false;
                if (Locked && !CauseContext.Evidence->Values.IsEmpty())
                {
                    LockedAt=Tick; SetInteger(Instance,TEXT("causally_locked_at"),Tick);
                    Instance->SetStringField(TEXT("causally_locked_phase"),D->Phases[0].PhaseId.ToString());
                    Provenance->SetObjectField(TEXT("causal_evidence"),CauseContext.Evidence);
                    if (D->Phases[0].DelayWorldTicks==0) SetInteger(Provenance,TEXT("causally_locked_at_world_tick"),Tick);
                }
            }
            if (D->Phases[0].DelayWorldTicks==0 && !PhaseConsequences(Store,D->Phases[0],C,InstanceId,LockedAt,Provenance,Error)) return false;
            S.ProvenanceJson=Write(Provenance);
            FOGWorldDirectorScheduleRecord Schedule;
            if (!Sink(S,Schedule,Error)) return false;
            if (Selection) Instance->SetStringField(TEXT("participation_schedule_id"),Schedule.ScheduleId.ToString());
            Instance->SetStringField(TEXT("schedule_id"),Schedule.ScheduleId.ToString()); SetInteger(Instance,TEXT("next_due_tick"),Schedule.ScheduledStartWorldTick);
            State->SetStringField(TEXT("instance_id"),InstanceId.ToString()); State->SetStringField(TEXT("owner_id"),C.ActorId.ToString()); SetInteger(State,TEXT("ordinal"),Ordinal+1); SetInteger(State,TEXT("next_check_tick"),0);
            if (!Store.UpsertEntity(InstanceId,TEXT("director_event_instance"),Tick,Write(Instance),Error) || !Store.UpsertEntity(Candidate,TEXT("director_candidate"),Tick,Write(State),Error)) return false;
            return true;
        },Error)) return false;
    }
    return true;
}

bool FOGWorldDirectorService::DescribeStrategicEventConsequences(const FOGEntityId& InstanceId,int64 Tick,
    TSharedPtr<FJsonObject>& Out,FString& Error) const
{
    Out=MakeShared<FJsonObject>(); Out->SetArrayField(TEXT("consequence_scopes"),{});
    bool Found=false; TSharedPtr<FJsonObject> State;
    if (!ReadEntity(Store,InstanceId,TEXT("director_event_instance"),Found,State,Error) || !Found) return false;
    FString Status; State->TryGetStringField(TEXT("status"),Status);
    if (Status==TEXT("completed") || Status==TEXT("cancelled") || Status==TEXT("failed")) return true;
    int64 Index=-1; if (!Integer(State,TEXT("phase_index"),Index,Error)) return false;
    const bool Activating=Index<0; if (Activating) Index=0;
    FOGWorldStrategicEventPhase Phase;
    if (!PhaseAt(State,Index,Phase,Error)) return false;
    if (Activating && Phase.DelayWorldTicks>0) return true;
    FOGStrategicRuleContext C;
    if (!ContextFor(Store,ObjectId(State,TEXT("scope_id")),Tick,C,Error)) return false;
    C.Bindings.Add(TEXT("event"),InstanceId);
    bool Ready=false,Eligible=false; TSharedPtr<FJsonObject> Selection;
    if (!ReadStrategicParticipation(InstanceId,State,Selection,Error) ||
        !OGDirectorParticipants::Recheck(Store,Selection,Index==0,C,Ready,Error) ||
        (Ready && !FOGStrategicRuleExecution::Evaluate(Store,Phase.EligibilityJson,C,Eligible,Error))) return false;
    Out->SetObjectField(TEXT("due_state_inputs"),C.Evidence);
    if (!Eligible) return true;
    int64 LockedAt=-1; FString LockPhase;
    State->TryGetStringField(TEXT("causally_locked_phase"),LockPhase);
    if (LockPhase==Phase.PhaseId.ToString() && State->HasField(TEXT("causally_locked_at")))
    {
        if (!Integer(State,TEXT("causally_locked_at"),LockedAt,Error)) return false;
        FOGStrategicRuleContext CauseContext=C; CauseContext.Evidence=MakeShared<FJsonObject>();
        bool Locked=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Phase.CausallyLockedPredicateJson,CauseContext,Locked,Error)) return false;
        if (!Locked || CauseContext.Evidence->Values.IsEmpty()) LockedAt=-1;
        else Out->SetObjectField(TEXT("causal_evidence"),CauseContext.Evidence);
    }
    return PhaseConsequences(Store,Phase,C,InstanceId,LockedAt,Out,Error);
}

bool FOGWorldDirectorService::AdvanceStrategicEvent(const FOGEntityId& InstanceId,int64 Tick,bool bOffline,
    const FOGStrategicScheduleSink& Sink,const FOGWorldStrategicEffectExecutor& Execute,FString& OutcomeJson,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || !Execute || !Sink) { Error=TEXT("Director progression requires authoritative effect and scheduling executors."); return false; }
    bool Found=false; TSharedPtr<FJsonObject> State;
    if (!ReadEntity(Store,InstanceId,TEXT("director_event_instance"),Found,State,Error) || !Found) return false;
    FString Status; State->TryGetStringField(TEXT("status"),Status);
    if (Status==TEXT("completed") || Status==TEXT("cancelled") || Status==TEXT("failed")) { OutcomeJson=DirectorAttemptOutcome(InstanceId,State); return true; }
    int64 Due=0,Index=-1;
    if (!Integer(State,TEXT("next_due_tick"),Due,Error) || !Integer(State,TEXT("phase_index"),Index,Error) || Tick<Due)
    { if (Error.IsEmpty()) Error=TEXT("Director phase cannot resolve before its canonical deadline."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Phases=nullptr; if (!State->TryGetArrayField(TEXT("phases"),Phases)) return false;
    TSharedPtr<FJsonObject> Selection;
    if (!ReadStrategicParticipation(InstanceId,State,Selection,Error)) return false;
    if (Selection)
    {
        const auto Current=ObjectId(State,TEXT("schedule_id"));
        FOGWorldDirectorScheduleRecord Scheduled; FOGWorldEvent Activation; TSharedPtr<FJsonObject> Policy;
        FString Kind;
        if (!Current.IsValid() || !Store.TryReadWorldDirectorSchedule(Current,Found,Scheduled,Error) || !Found ||
            !ReadCanonicalActivation(Scheduled,Tick,Activation,Error) || !Read(Scheduled.DecisionProvenanceJson,Policy,Error) ||
            ObjectId(Policy,TEXT("subject_id"))!=InstanceId || ObjectId(Policy,TEXT("owner_id"))!=ObjectId(State,TEXT("owner_id")) ||
            !Policy->TryGetStringField(TEXT("action_kind"),Kind) || Kind!=TEXT("director_event"))
        { if (Error.IsEmpty()) Error=TEXT("Live Director participation requires this phase's canonical activation."); return false; }
    }
    if (Index<0)
    {
        Index=0; State->SetStringField(TEXT("status"),TEXT("active")); SetInteger(State,TEXT("activated_tick"),Tick); SetInteger(State,TEXT("phase_index"),Index);
        FOGWorldStrategicEventPhase First; if (!PhaseAt(State,Index,First,Error) || First.DelayWorldTicks>MAX_int64-Tick) return false;
        if (First.DelayWorldTicks>0)
        {
            if (!SchedulePhase(Store,InstanceId,State,Selection,Tick,Tick+First.DelayWorldTicks,First,bOffline,Sink,Error) || !Store.UpsertEntity(InstanceId,TEXT("director_event_instance"),Tick,Write(State),Error)) return false;
            OutcomeJson=DirectorAttemptOutcome(InstanceId,State); return true;
        }
    }
    FOGWorldStrategicEventPhase Phase;
    if (!PhaseAt(State,Index,Phase,Error)) return false;
    FOGStrategicRuleContext C; if (!ContextFor(Store,ObjectId(State,TEXT("scope_id")),Tick,C,Error)) return false;
    C.Bindings.Add(TEXT("event"),InstanceId);
    bool Ready=false,Eligible=false;
    if (!OGDirectorParticipants::Recheck(Store,Selection,Index==0,C,Ready,Error) ||
        (Ready && !FOGStrategicRuleExecution::Evaluate(Store,Phase.EligibilityJson,C,Eligible,Error))) return false;
    if (!Eligible && Phase.bWaitForEligibility)
    {
        if (Phase.RetryWorldTicks<=0 || Phase.RetryWorldTicks>MAX_int64-Tick ||
            !SchedulePhase(Store,InstanceId,State,Selection,Tick,Tick+Phase.RetryWorldTicks,Phase,bOffline,Sink,Error)) return false;
        State->SetStringField(TEXT("phase_state"),TEXT("waiting"));
        State->SetBoolField(TEXT("effects_applied"),false);
    }
    else
    {
        int64 Attempt=0;
        if (State->HasField(TEXT("phase_attempt")) && !Integer(State,TEXT("phase_attempt"),Attempt,Error)) return false;
        if (Attempt<0 || Attempt==MAX_int64) { Error=TEXT("Director phase attempt ordinal is not representable."); return false; }
        FOGWorldEvent Event; Event.EventId=Stable(InstanceId.ToString()+TEXT(":phase:")+LexToString(Index)+TEXT(":attempt:")+LexToString(Attempt));
        Event.EventType=Ready?TEXT("world.strategic_resolved"):TEXT("world.strategic_participants_unavailable");
        Event.WorldTick=Tick; Event.PrimaryEntity=InstanceId;
        const auto Recipient=Selection?ObjectId(State,TEXT("owner_id")):C.ActorId;
        Event.RelatedEntities={Recipient,C.SubjectId}; Event.bChronicleEligible=true;
        auto Payload=PhaseSourceProjection(Phase,C); Payload->SetStringField(TEXT("phase_id"),Phase.PhaseId.ToString());
        if (Eligible) OGDirectorParticipants::Project(C,Payload,&Event.RelatedEntities);
        else Payload->RemoveField(TEXT("participants"));
        Payload->SetStringField(TEXT("summary"),Phase.Summary.ToString()); Payload->SetBoolField(TEXT("eligible"),Eligible); Payload->SetBoolField(TEXT("offline"),bOffline);
        Payload->SetObjectField(TEXT("world_state_inputs"),C.Evidence); Payload->SetObjectField(TEXT("definition_provenance"),State->GetObjectField(TEXT("provenance")));
        SetInteger(Payload,TEXT("attempt_ordinal"),Attempt);
        Payload->SetStringField(TEXT("effect_status"),Eligible?TEXT("applied"):TEXT("skipped"));
        Payload->SetBoolField(TEXT("effects_applied"),Eligible);
        if (!Eligible)
        {
            Payload->SetStringField(TEXT("authored_summary"),Phase.Summary.ToString());
            Payload->SetStringField(TEXT("summary"),Ready?TEXT("The event could not proceed under the current conditions."):
                TEXT("The original participants were no longer available for this event."));
        }
        // All rows of a kind share this actual phase receipt and deterministic ordinals.
        if (Eligible) for (const auto& Effect:Phase.Effects)
        {
            if (ReceiptEffects(Effect.Kind))
            {
                TArray<TSharedPtr<FJsonValue>> Resolved;
                if (!EffectRows(Effect,C,Resolved,Error)) return false;
                const TArray<TSharedPtr<FJsonValue>>* Existing=nullptr;
                TArray<TSharedPtr<FJsonValue>> Combined;
                if (Payload->TryGetArrayField(ReceiptField(Effect.Kind),Existing)) Combined=*Existing;
                Combined.Append(Resolved); Payload->SetArrayField(ReceiptField(Effect.Kind),Combined);
            }
        }
        Event.PayloadJson=Write(Payload);
        if (!Store.BeginTransaction(Error)) return false;
        bool PhaseTransactionOpen=true;
        ON_SCOPE_EXIT
        {
            if (PhaseTransactionOpen)
            {
                FString RollbackError;
                if (!Store.RollbackTransaction(RollbackError)) Error+=TEXT(" | Phase rollback: ")+RollbackError;
            }
        };
        if (!Store.AppendWorldEvent(Event,Error)) return false;
        bool Succeeded=true; FString FailureReason;
        if (Eligible && !Execute(Phase.Effects,C,Event.EventId,Succeeded,FailureReason,Error)) return false;
        if (!Succeeded)
        {
            if (!Store.RollbackTransaction(Error)) return false;
            PhaseTransactionOpen=false;
            // The producer and every partial effect were rolled back together.
            // This distinct receipt can never authorize unapplied consequences.
            for (const auto& Effect:Phase.Effects) if (ReceiptEffects(Effect.Kind)) Payload->RemoveField(ReceiptField(Effect.Kind));
            Payload->RemoveField(TEXT("participants")); Event.RelatedEntities={C.ActorId,C.SubjectId};
            const bool Retry=Phase.bWaitForEffects;
            Event.EventType=Retry?TEXT("world.strategic_blocked"):TEXT("world.strategic_failed");
            if (FailureReason.IsEmpty()) FailureReason=TEXT("The phase's actual gameplay prerequisites could not be fulfilled.");
            Payload->SetStringField(TEXT("authored_summary"),Phase.Summary.ToString());
            Payload->SetStringField(TEXT("summary"),FailureReason);
            Payload->SetStringField(TEXT("failure_reason"),FailureReason);
            Payload->SetStringField(TEXT("effect_status"),Retry?TEXT("blocked"):TEXT("failed"));
            Payload->SetBoolField(TEXT("effects_applied"),false);
            Event.PayloadJson=Write(Payload);
            if (!Store.AppendWorldEvent(Event,Error)) return false;
            State->SetStringField(TEXT("phase_state"),Retry?TEXT("blocked"):TEXT("failed"));
            State->SetStringField(TEXT("failure_reason"),FailureReason);
            State->SetBoolField(TEXT("effects_applied"),false);
            SetInteger(State,TEXT("phase_attempt"),Attempt+1);
            if (Retry)
            {
                if (Phase.RetryWorldTicks<=0 || Phase.RetryWorldTicks>MAX_int64-Tick ||
                    !SchedulePhase(Store,InstanceId,State,Selection,Tick,Tick+Phase.RetryWorldTicks,Phase,bOffline,Sink,Error)) return false;
            }
            else
            {
                State->SetStringField(TEXT("status"),TEXT("failed")); SetInteger(State,TEXT("completed_tick"),Tick);
                SetInteger(State,TEXT("next_due_tick"),-1);
            }
        }
        else
        {
            if (!Store.CommitTransaction(Error)) return false;
            PhaseTransactionOpen=false;
            State->SetBoolField(TEXT("effects_applied"),Eligible);
            State->SetStringField(TEXT("phase_state"),Eligible?TEXT("completed"):TEXT("skipped"));
            State->RemoveField(TEXT("failure_reason"));
            ++Index; SetInteger(State,TEXT("phase_index"),Index); SetInteger(State,TEXT("phase_attempt"),0);
            if (Index>=Phases->Num())
            { State->SetStringField(TEXT("status"),TEXT("completed")); SetInteger(State,TEXT("completed_tick"),Tick); SetInteger(State,TEXT("next_due_tick"),-1); }
            else
            {
                FOGWorldStrategicEventPhase Next; if (!PhaseAt(State,Index,Next,Error) || Next.DelayWorldTicks>MAX_int64-Tick ||
                    !SchedulePhase(Store,InstanceId,State,Selection,Tick,Tick+Next.DelayWorldTicks,Next,bOffline,Sink,Error)) return false;
            }
        }
        if (!Succeeded || !Phase.Summary.IsEmpty())
        {
            // The canonical event retains the full audit, including private
            // eligibility evidence. A report carries the observed outcome,
            // not package identities, unpublished outcomes or internal facts.
            auto Visible=MakeShared<FJsonObject>();
            for (const TCHAR* Field:{TEXT("summary"),TEXT("failure_reason"),TEXT("effect_status"),
                TEXT("effects_applied"),TEXT("eligible"),TEXT("offline")})
                if (const auto* Value=Payload->Values.Find(Field)) Visible->SetField(Field,*Value);
            FOGEntityId Report;
            if (!FOGReportService(Store).CreateReport(Recipient,Event.EventId,TEXT("world_evolution"),
                Phase.ReportPriority,Tick,Write(Visible),Report,Error)) return false;
        }
        State->SetStringField(TEXT("last_event_id"),Event.EventId.ToString());
    }
    SetInteger(State,TEXT("updated_tick"),Tick); OutcomeJson=DirectorAttemptOutcome(InstanceId,State);
    return Store.UpsertEntity(InstanceId,TEXT("director_event_instance"),Tick,Write(State),Error);
}
