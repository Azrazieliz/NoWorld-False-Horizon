#include "World/OGWorldExplorationService.h"
#include "OGWorldCatchment.h"
#include "World/OGWorldSurface.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGSharedWorldStateService.h"
#include "World/OGGatheringDispatch.h"
#include "World/OGProjectService.h"
#include "World/OGStrategicOutcomeScope.h"
#include "Runtime/OGFoundationCharacterRuntime.h"
#include "JsonObjectConverter.h"
#include "Misc/SecureHash.h"
#include "Misc/ScopeExit.h"
#include "OGMilitaryLogisticsInternal.h"

using namespace OGMilitaryLogistics;

namespace
{
class FExplorationContactCursor
{
public:
    FExplorationContactCursor(IOGWorldStore& InStore,const FOGEntityId& InActor,
        const FOGContentId& InDefinition,const FOGEntityId& InLocation)
        :Store(InStore),Actor(InActor),Location(InLocation),Definition(InDefinition) {}

    bool Next(FOGEntityId& Out,FString& Error)
    {
        Out={};
        if (Index==Page.Num())
        {
            if (Finished) return true;
            FOGEntityId More;
            if (!Store.ListExplorationContactsPage(Actor,Definition,Location,After,32,Page,More,Error))
                return false;
            if (More.IsValid() && (Page.IsEmpty() || More!=Page.Last() ||
                (After.IsValid() && More.ToString()<=After.ToString())))
            { Error=TEXT("Exploration contacts did not advance."); return false; }
            Index=0; After=More; Finished=!After.IsValid();
        }
        if (Page.IsValidIndex(Index)) Out=Page[Index++];
        return true;
    }
private:
    IOGWorldStore& Store;
    FOGEntityId Actor,Location,After;
    FOGContentId Definition;
    TArray<FOGEntityId> Page;
    int32 Index=0;
    bool Finished=false;
};

FOGEntityId ExplorationId(const FString& Text)
{ FGuid Value; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,Value); return FOGEntityId(Value); }
FOGEntityId Destination(const UOGWorldExplorationDefinition& D)
{ return D.DestinationLocationId.IsValid()?D.DestinationLocationId:D.OriginLocationId; }
bool ExplorationSource(const UOGWorldExplorationDefinition& D,FString& Out,FString& Error)
{
    FString Json;
    if (!FJsonObjectConverter::UStructToJsonObjectString(D.GetClass(),&D,Json,0,0))
    { Error=TEXT("The installed exploration source cannot be retained."); return false; }
    Out=FMD5::HashAnsiString(*Json); return true;
}
bool LoadExploration(IOGWorldStore& Store,const FOGEntityId& Operation,TSharedPtr<FJsonObject>& State,
    int64& Created,UOGWorldExplorationDefinition*& D,FString& Error,FOGOptionalPackageHost* Host)
{
    if (!Read(Store,Operation,TEXT("exploration_operation"),State,Created,Error)) return false;
    auto* Library=UOGDefinitionLibrary::Get();
    D=Library?Cast<UOGWorldExplorationDefinition>(Library->Resolve(UOGWorldExplorationDefinition::SystemId(),FOGContentId(State->GetStringField(TEXT("definition_id"))))):nullptr;
    if (!D || !D->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The exact exploration action definition is unavailable."); return false; }
    FString Hash;
    if (!ExplorationSource(*D,Hash,Error)) return false;
    if (Hash!=State->GetStringField(TEXT("definition_fingerprint")))
    { Error=TEXT("An active exploration action retains its original authored requirements and consequences."); return false; }
    TSharedPtr<FJsonObject> Provenance;
    return FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*D,Host,Provenance,Error);
}
bool ExplorationContext(IOGWorldStore& Store,const UOGWorldExplorationDefinition& D,const FOGEntityId& Operation,
    const TSharedPtr<FJsonObject>& State,int64 At,bool Offline,FOGStrategicRuleContext& C,FString& Error,FOGOptionalPackageHost* Host)
{
    C={}; C.ActorId=Id(State,TEXT("actor_id")); C.SubjectId=Operation; C.TargetId=Id(State,TEXT("target_id"));
    if (!C.TargetId.IsValid()) C.TargetId=Destination(D);
    C.WorldTick=At; C.PackageHost=Host; C.Facts=MakeShared<FJsonObject>(); C.Evidence=MakeShared<FJsonObject>();
    C.Bindings.Add(TEXT("owner"),Id(State,TEXT("owner_id"))); C.Bindings.Add(TEXT("origin"),D.OriginLocationId);
    C.Bindings.Add(TEXT("destination"),Destination(D)); C.Bindings.Add(TEXT("cause"),Id(State,TEXT("cause_event_id")));
    C.Bindings.Add(TEXT("physical_witness"),Id(State,TEXT("native_witness_id")));
    C.Facts->SetObjectField(TEXT("operation"),State); C.Facts->SetBoolField(TEXT("offline"),Offline);
    FOGWorldIndividualView Individual;
    if (!FOGCharacterWorldStateService(Store).ReadIndividual(C.ActorId,At,Individual,Error)) return false;
    C.Facts->SetBoolField(TEXT("actor_available"),Individual.bAvailable);
    bool Commandable=false;
    if (!FOGCharacterWorldStateService(Store).CanCommandIndividual(Id(State,TEXT("owner_id")),C.ActorId,At,NAME_None,Commandable,Error)) return false;
    C.Facts->SetBoolField(TEXT("owner_can_command"),Commandable);
    bool Departed=false; State->TryGetBoolField(TEXT("native_departed"),Departed);
    C.Facts->SetBoolField(TEXT("native_contact_present"),!Departed);
    TSharedPtr<FJsonObject> IndividualFacts;
    if (!FOGCharacterWorldStateService(Store).BuildIndividualFacts(C.ActorId,At,IndividualFacts,Error)) return false;
    C.Facts->SetObjectField(TEXT("individual"),IndividualFacts);
    bool Found=false; FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(C.ActorId,Found,Presence,Error)) return false;
    const bool Actual=Found && Presence.UpdatedWorldTick<=At;
    if (Actual) C.LocationId=Presence.LocationId;
    C.Facts->SetBoolField(TEXT("still_at_origin"),Actual && Presence.LocationId==D.OriginLocationId);
    FOGLocationRecord Origin,Target;
    if (!Store.TryReadLocation(D.OriginLocationId,Found,Origin,Error)) return false;
    if (!Found || Origin.CreatedWorldTick>At || Origin.LatestGeometryWorldTick>At)
    { Error=TEXT("Exploration requires the actual current origin geography."); return false; }
    if (!Store.TryReadLocation(Destination(D),Found,Target,Error)) return false;
    if (!Found || Target.CreatedWorldTick>At || Target.LatestGeometryWorldTick>At)
    { Error=TEXT("Exploration requires an established current destination, not a fabricated map position."); return false; }
    C.TerritoryId=Origin.TerritoryId; C.Bindings.Add(TEXT("destination_territory"),Target.TerritoryId);
    FOGWorldSiteGround Departure,Arrival;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,Origin.LocationId,At,Departure,Error) ||
        !FOGWorldSurfaceService::ReadSupportAt(Store,Target.LocationId,At,Arrival,Error)) return false;
    if (!OGWorldCatchment::Attach(Store,Origin.LocationId,At,C.Facts,TEXT("origin_terrain"),Error) ||
        !OGWorldCatchment::Attach(Store,Target.LocationId,At,C.Facts,TEXT("destination_terrain"),Error)) return false;
    C.Facts->SetBoolField(TEXT("origin_supported"),Departure.CanRealize());
    C.Facts->SetBoolField(TEXT("destination_supported"),Arrival.CanRealize());
    if (Departure.Receipt.IsValid()) C.Bindings.Add(TEXT("origin_ground_receipt"),Departure.Receipt);
    if (Arrival.Receipt.IsValid()) C.Bindings.Add(TEXT("destination_ground_receipt"),Arrival.Receipt);
    C.Facts->SetBoolField(TEXT("origin_accessible"),Origin.bPhysicallyAccessible);
    C.Facts->SetBoolField(TEXT("destination_accessible"),Target.bPhysicallyAccessible);
    FOGEntityId OriginReality,OriginTime,TargetReality,TargetTime;
    FOGRealityGraphService Reality(Store);
    if (!Reality.ResolveLocationRealityTime(D.OriginLocationId,At,OriginReality,OriginTime,Error) ||
        !Reality.ResolveLocationRealityTime(Destination(D),At,TargetReality,TargetTime,Error)) return false;
    C.Bindings.Add(TEXT("origin_reality"),OriginReality); C.Bindings.Add(TEXT("destination_reality"),TargetReality);
    const bool Cross=OriginReality!=TargetReality; C.Facts->SetBoolField(TEXT("cross_reality"),Cross);
    bool JunctionOpen=false;
    if (D.RealityJunctionId.IsValid())
    {
        FOGJunctionRecord Junction;
        if (!Store.TryReadJunction(D.RealityJunctionId,Found,Junction,Error)) return false;
        JunctionOpen=Found && Junction.State==TEXT("open") && Junction.FromRealityId==OriginReality && Junction.ToRealityId==TargetReality;
        C.Bindings.Add(TEXT("junction"),D.RealityJunctionId);
    }
    C.Facts->SetBoolField(TEXT("junction_open"),JunctionOpen);
    bool Exceptional=false;
    if (Cross && !JunctionOpen && !Condition(Store,D.ExceptionalCrossingRequirementsJson,C,Exceptional,Error)) return false;
    C.Facts->SetBoolField(TEXT("crossing_permitted"),!Cross || JunctionOpen || Exceptional);
    FOGWorldEvent Cause;
    if (!Store.TryReadWorldEvent(Id(State,TEXT("cause_event_id")),Found,Cause,Error)) return false;
    if (!Found || Cause.WorldTick>At) { Error=TEXT("Exploration has lost its actual initiating evidence."); return false; }
    TSharedPtr<FJsonObject> Source;
    if (!Parse(Cause.PayloadJson,Source,Error)) return false;
    C.Facts->SetObjectField(TEXT("source"),Source); C.Facts->SetStringField(TEXT("source_event_type"),Cause.EventType.ToString());
    bool Witnessed=false; const auto WitnessId=Id(State,TEXT("native_witness_id"));
    if (WitnessId.IsValid())
    {
        FOGWorldEvent Witness; TSharedPtr<FJsonObject> Proof;
        if (!Store.TryReadWorldEvent(WitnessId,Found,Witness,Error)) return false;
        if (Found && Witness.EventType==TEXT("world.exploration_observed") && Witness.WorldTick<=At &&
            Witness.RelatedEntities.Contains(C.ActorId) && Parse(Witness.PayloadJson,Proof,Error))
            Witnessed=Id(Proof,TEXT("actor_id"))==C.ActorId && Id(Proof,TEXT("location_id"))==Destination(D) &&
                Proof->GetStringField(TEXT("definition_id"))==D.DefinitionId.ToString();
    }
    C.Facts->SetBoolField(TEXT("native_witnessed"),Witnessed);
    int64 Limit=-1; if (State->HasField(TEXT("deadline_tick")) && !Tick(State,TEXT("deadline_tick"),Limit,Error)) return false;
    C.Facts->SetBoolField(TEXT("deadline_reached"),Limit>=0 && At>=Limit);
    return true;
}
bool SelectExploration(IOGWorldStore& Store,const UOGWorldExplorationDefinition& D,FOGStrategicRuleContext& C,
    const FOGWorldExplorationOutcome*& Out,bool& Interrupted,FString& Error)
{
    Out=nullptr; Interrupted=!C.Facts->GetBoolField(TEXT("actor_available")) || !C.Facts->GetBoolField(TEXT("still_at_origin"));
    Interrupted|=D.ActionKind!=TEXT("exposure") && !C.Facts->GetBoolField(TEXT("owner_can_command"));
    Interrupted|=(D.bRequiresContinuousNativeContact || D.ActionKind==TEXT("exposure")) && !C.Facts->GetBoolField(TEXT("native_contact_present"));
    bool Continue=false;
    if (!Condition(Store,D.ContinuationRequirementsJson,C,Continue,Error)) return false;
    C.Facts->SetBoolField(TEXT("continuation_allowed"),Continue); Interrupted|=!Continue;
    for (const auto& Outcome:D.Outcomes)
    {
        bool Match=false;
        if (!Condition(Store,Outcome.RequirementsJson,C,Match,Error)) return false;
        if (!Match) continue;
        if (C.Facts->GetBoolField(TEXT("deadline_reached")) && (Outcome.State==TEXT("repeat") || Outcome.State==TEXT("wait"))) continue;
        if (Interrupted && Outcome.State!=TEXT("interrupted") && Outcome.State!=TEXT("failed")) continue;
        if ((Outcome.bMoveToDestination || Outcome.bDiscoverLocation || Outcome.State==TEXT("completed")) &&
            D.bRequiresNativeWitness && !C.Facts->GetBoolField(TEXT("native_witnessed"))) continue;
        if (Outcome.bMoveToDestination && !C.Facts->GetBoolField(TEXT("crossing_permitted"))) continue;
        Out=&Outcome; break;
    }
    return true;
}
bool ExplorationPayload(const UOGWorldExplorationDefinition& D,const FOGWorldExplorationOutcome& Outcome,
    const FOGStrategicRuleContext& C,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    Out=MakeShared<FJsonObject>(); Put(Out,TEXT("actor_id"),C.ActorId); Put(Out,TEXT("operation_id"),C.SubjectId);
    Put(Out,TEXT("target_id"),C.TargetId); Put(Out,TEXT("origin_location_id"),D.OriginLocationId);
    Put(Out,TEXT("destination_location_id"),Destination(D)); Out->SetStringField(TEXT("definition_id"),D.DefinitionId.ToString());
    Out->SetStringField(TEXT("mechanism"),D.Mechanism.ToString()); Out->SetStringField(TEXT("outcome_id"),Outcome.OutcomeId.ToString());
    Out->SetStringField(TEXT("state"),Outcome.State.ToString()); Out->SetObjectField(TEXT("facts"),C.Facts);
    Out->SetBoolField(TEXT("moved_to_destination"),Outcome.bMoveToDestination);
    Out->SetObjectField(TEXT("resolution_evidence"),C.Evidence); Put(Out,TEXT("cause_event_id"),C.Bindings.FindRef(TEXT("cause")));
    if (Outcome.bDiscoverLocation)
    { Put(Out,TEXT("revealed_location_id"),Destination(D)); Out->SetNumberField(TEXT("reported_location_knowledge_level"),static_cast<int32>(Outcome.DiscoveryLevel)); }
    for (const auto& Effect:Outcome.Effects)
        if (Effect.Kind==TEXT("territorial_outcomes") || Effect.Kind==TEXT("facility_outcomes") || Effect.Kind==TEXT("geography_outcomes") ||
            Effect.Kind==TEXT("individual_origins") || Effect.Kind==TEXT("individual_origin"))
        {
            TSharedPtr<FJsonObject> P; if (!Parse(Effect.PayloadJson,P,Error)) return false;
            TArray<TSharedPtr<FJsonValue>> Input,Rows,Combined; const TArray<TSharedPtr<FJsonValue>>* Authored=nullptr;
            if (Effect.Kind==TEXT("individual_origin")) Input.Add(MakeShared<FJsonValueObject>(P));
            else if (P->TryGetArrayField(TEXT("outcomes"),Authored)) Input=*Authored;
            else { Error=TEXT("Exploration consequences need their actual source outcome rows."); return false; }
            FString Text; FJsonSerializer::Serialize(Input,TJsonWriterFactory<>::Create(&Text));
            if (!FOGStrategicOutcomeScope::ResolveArray(Text,C,Rows,Error)) return false;
            const FString Field=Effect.Kind==TEXT("individual_origin")?TEXT("individual_origins"):Effect.Kind.ToString();
            const TArray<TSharedPtr<FJsonValue>>* Existing=nullptr;
            if (Out->TryGetArrayField(Field,Existing)) Combined=*Existing;
            Combined.Append(Rows); Out->SetArrayField(Field,Combined);
        }
    return true;
}
void ExplorationTimer(const TSharedPtr<FJsonObject>& State,int64 At,int64 Duration,bool Local,int64 Due)
{
    PutTick(State,TEXT("timer_start_tick"),At); PutTick(State,TEXT("timer_duration_ticks"),Duration);
    State->SetBoolField(TEXT("timer_local"),Local); PutTick(State,TEXT("next_due_tick"),Due);
}
bool ExplorationWait(IOGWorldStore& Store,const UOGWorldExplorationDefinition& D,const TSharedPtr<FJsonObject>& State,int64 At,int64& Due,FString& Error)
{
    Due=-1; if (D.ReconsiderationTicks>0 && !Deadline(Store,D.OriginLocationId,At,D.ReconsiderationTicks,D.bLocalDuration,Due,Error)) return false;
    int64 Limit=-1; if (!Tick(State,TEXT("deadline_tick"),Limit,Error)) return false;
    if (Limit>At && (Due<0 || Limit<Due)) Due=Limit;
    ExplorationTimer(State,At,D.ReconsiderationTicks,D.bLocalDuration,Due); return true;
}
}

bool UOGWorldExplorationDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || !OriginLocationId.IsValid() || Mechanism.IsNone() || !ArrivalLocalPosition.IsFinite() ||
        (ActionKind!=TEXT("survey") && ActionKind!=TEXT("traverse") && ActionKind!=TEXT("interact") && ActionKind!=TEXT("exposure")) ||
        DurationTicks<0 || ReconsiderationTicks<0 || DeadlineTicks<0 || RepeatLocalTicks<0 || Outcomes.IsEmpty() ||
        (ActionKind==TEXT("traverse") && (!DestinationLocationId.IsValid() || DestinationLocationId==OriginLocationId || ArrivalMovementContext.IsNone())) ||
        (RepeatLocalTicks>0 && (ActionKind!=TEXT("exposure") || bReserveActor)) ||
        AdmissionRequestedIrreversibleLossBps<0 || AdmissionRequestedIrreversibleLossBps>10000 || AdmissionMaximumOfflineLossBps<0 || AdmissionMaximumOfflineLossBps>10000)
    { Error=TEXT("Exploration needs authored geography, mechanism, exact timing and actual executable outcomes."); return false; }
    for (const auto* Predicate:{&SourceRequirementsJson,&AdmissionRequirementsJson,&ContinuationRequirementsJson,&ExceptionalCrossingRequirementsJson})
        if (!FOGStrategicRuleExecution::ValidatePredicate(*Predicate,Error)) return false;
    for (const auto& Cost:Costs) if (!Cost.ResourceId.IsValid() || Cost.Amount<0)
    { Error=TEXT("Exploration resource costs must be actual nonnegative authored amounts."); return false; }
    TSet<FName> Names;
    for (const auto& O:Outcomes)
    {
        if (O.OutcomeId.IsNone() || Names.Contains(O.OutcomeId) ||
            (O.State!=TEXT("completed") && O.State!=TEXT("failed") && O.State!=TEXT("interrupted") && O.State!=TEXT("repeat") && O.State!=TEXT("wait")) ||
            (O.State==TEXT("repeat") && RepeatLocalTicks<=0) || (O.bMoveToDestination && ActionKind!=TEXT("traverse")) ||
            O.InjurySeverityBps<0 || O.InjurySeverityBps>10000 || (O.InjurySeverityBps>0 && O.InjuryState.IsNone()) ||
            O.RequestedIrreversibleLossBps<0 || O.RequestedIrreversibleLossBps>10000 || O.MaximumOfflineLossBps<0 || O.MaximumOfflineLossBps>10000 ||
            (O.InjurySeverityBps>0 && O.RequestedIrreversibleLossBps==0))
        { Error=TEXT("Exploration outcome identity, causal consequences or offline assessment is incomplete."); return false; }
        Names.Add(O.OutcomeId);
        if (!FOGStrategicRuleExecution::ValidatePredicate(O.RequirementsJson,Error)) return false;
        for (const auto& Effect:O.Effects)
        {
            TSharedPtr<FJsonObject> P;
            if (Effect.Kind.IsNone() || !UOGDefinitionLibrary::ValidateUnambiguousJson(Effect.PayloadJson,Error) || !Parse(Effect.PayloadJson,P,Error)) return false;
        }
    }
    return true;
}

bool FOGWorldExplorationService::Begin(const FOGWorldExplorationRequest& R,int64 At,FOGEntityId& OutOperation,
    int64& OutDue,FString& Error,FOGOptionalPackageHost* Host)
{
    OutOperation={}; OutDue=-1;
    auto* Library=UOGDefinitionLibrary::Get();
    auto* D=Library?Cast<UOGWorldExplorationDefinition>(Library->Resolve(UOGWorldExplorationDefinition::SystemId(),R.DefinitionId)):nullptr;
    if (!D || !D->ValidateDefinition(Error) || !R.RequestId.IsValid() || !R.OwnerId.IsValid() || !R.ActorId.IsValid() || !R.CauseEventId.IsValid() || At<0)
    { if (Error.IsEmpty()) Error=TEXT("Exploration requires a real actor, canonical initiating evidence and an installed action."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    const auto Operation=ExplorationId(R.RequestId.ToString()+TEXT(":exploration")); bool Found=false; FOGWorldEvent Prior;
    if (!Store.TryReadWorldEvent(R.RequestId,Found,Prior,Error)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> P,State; int64 Created=0;
        if (Prior.EventType!=TEXT("world.exploration_started") || Prior.PrimaryEntity!=R.OwnerId || !Parse(Prior.PayloadJson,P,Error) ||
            Id(P,TEXT("actor_id"))!=R.ActorId || P->GetStringField(TEXT("definition_id"))!=R.DefinitionId.ToString() ||
            Id(P,TEXT("cause_event_id"))!=R.CauseEventId || !Read(Store,Operation,TEXT("exploration_operation"),State,Created,Error) ||
            !Tick(State,TEXT("next_due_tick"),OutDue,Error)) return false;
        if (!Store.CommitTransaction(Error)) return false; Committed=true; OutOperation=Operation; return true;
    }
    bool Commandable=false;
    if (!FOGCharacterWorldStateService(Store).CanCommandIndividual(R.OwnerId,R.ActorId,At,NAME_None,Commandable,Error)) return false;
    if (!Commandable) { Error=TEXT("The actor is not available under the actual exploration command authority."); return false; }
    if (D->bRequiresUnassignedActor)
    {
        TSet<FOGEntityId> Reserved; bool Project=false;
        if (!FOGGatheringDispatch::ReadAssignedParticipants(Store,Reserved,Error) ||
            !FOGProjectService::IsAssigneeCommitted(Store,R.ActorId,At,MAX_int64,{},Project,Error)) return false;
        if (Reserved.Contains(R.ActorId) || Project) { Error=TEXT("The actor is committed to another actual assignment."); return false; }
    }
    auto State=MakeShared<FJsonObject>(); State->SetStringField(TEXT("schema"),TEXT("exploration_operation.v1"));
    Put(State,TEXT("owner_id"),R.OwnerId); Put(State,TEXT("actor_id"),R.ActorId); Put(State,TEXT("request_id"),R.RequestId);
    Put(State,TEXT("cause_event_id"),R.CauseEventId); Put(State,TEXT("target_id"),D->TargetEntityId.IsValid()?D->TargetEntityId:R.TargetId);
    Put(State,TEXT("location_id"),D->OriginLocationId); Put(State,TEXT("destination_location_id"),Destination(*D));
    State->SetStringField(TEXT("definition_id"),D->DefinitionId.ToString()); State->SetStringField(TEXT("status"),TEXT("active"));
    State->SetBoolField(TEXT("reserves_actor"),D->bReserveActor); PutTick(State,TEXT("created_tick"),At); PutTick(State,TEXT("sequence"),0);
    FOGStrategicRuleContext C;
    if (!ExplorationContext(Store,*D,Operation,State,At,false,C,Error,Host)) return false;
    bool Source=false,Eligible=false;
    if (!Condition(Store,D->SourceRequirementsJson,C,Source,Error) || !Condition(Store,D->AdmissionRequirementsJson,C,Eligible,Error)) return false;
    if (!Source || !Eligible || !C.Facts->GetBoolField(TEXT("still_at_origin")) || !C.Facts->GetBoolField(TEXT("crossing_permitted")))
    { Error=TEXT("Actual source, traversal capabilities, geography or access requirements do not permit this action."); return false; }
    if (!Consume(Store,R.OwnerId,D->Costs,At,Error) || !Deadline(Store,D->OriginLocationId,At,D->DurationTicks,D->bLocalDuration,OutDue,Error)) return false;
    PutTick(State,TEXT("earliest_tick"),OutDue); PutTick(State,TEXT("action_started_tick"),At);
    int64 Limit=-1;
    if (D->DeadlineTicks>0 && !Deadline(Store,D->OriginLocationId,At,D->DeadlineTicks,D->bLocalDuration,Limit,Error)) return false;
    PutTick(State,TEXT("deadline_tick"),Limit); PutTick(State,TEXT("minimum_duration_ticks"),D->DurationTicks);
    PutTick(State,TEXT("deadline_duration_ticks"),D->DeadlineTicks); State->SetBoolField(TEXT("action_local_duration"),D->bLocalDuration);
    ExplorationTimer(State,At,D->DurationTicks,D->bLocalDuration,OutDue);
    FString Fingerprint;
    if (!ExplorationSource(*D,Fingerprint,Error)) return false;
    State->SetStringField(TEXT("definition_fingerprint"),Fingerprint);
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*D,Host,Provenance,Error)) return false;
    State->SetObjectField(TEXT("provenance"),Provenance); State->SetNumberField(TEXT("requested_loss_bps"),0);
    State->SetNumberField(TEXT("maximum_loss_bps"),0); State->SetBoolField(TEXT("protected_collapse"),false); State->SetBoolField(TEXT("causally_locked"),false);
    FOGWorldEvent Receipt; Receipt.EventId=R.RequestId; Receipt.EventType=TEXT("world.exploration_started");
    Receipt.PrimaryEntity=R.OwnerId; Receipt.RelatedEntities={Operation,R.ActorId,D->OriginLocationId,Destination(*D),R.CauseEventId}; Receipt.WorldTick=At;
    Receipt.PayloadJson=Json(State); Receipt.bChronicleEligible=true;
    if (!Write(Store,Operation,TEXT("exploration_operation"),State,At,At,Error) || !Store.AppendWorldEvent(Receipt,Error) || !Store.CommitTransaction(Error)) return false;
    Committed=true; OutOperation=Operation; return true;
}

bool FOGWorldExplorationService::DescribeConsequences(const FOGEntityId& Operation,int64 At,bool Offline,
    TSharedPtr<FJsonObject>& Out,FString& Error,FOGOptionalPackageHost* Host)
{
    Out=ConsequenceAssessment({},0,0,false); TSharedPtr<FJsonObject> State; int64 Created=0,Due=-1;
    UOGWorldExplorationDefinition* D=nullptr;
    if (!LoadExploration(Store,Operation,State,Created,D,Error,Host) || !Tick(State,TEXT("next_due_tick"),Due,Error)) return false;
    if (Due<0 || At<Due || (State->GetStringField(TEXT("status"))!=TEXT("active") && State->GetStringField(TEXT("status"))!=TEXT("waiting"))) return true;
    FOGStrategicRuleContext C; const FOGWorldExplorationOutcome* Selected=nullptr; bool Interrupted=false;
    if (!ExplorationContext(Store,*D,Operation,State,At,Offline,C,Error,Host) || !SelectExploration(Store,*D,C,Selected,Interrupted,Error)) return false;
    if (!Selected) return true;
    TSet<FOGEntityId> Owners;
    for (const auto& Binding:Selected->ConsequenceScopeBindings)
    { const auto Owner=FOGStrategicRuleExecution::ResolveEntity(Binding.ToString(),C); if (Owner.IsValid()) Owners.Add(Owner); }
    if (Selected->InjurySeverityBps>0)
    {
        FOGWorldIndividualView Person;
        if (!FOGCharacterWorldStateService(Store).ReadIndividual(C.ActorId,At,Person,Error)) return false;
        if (Person.ContractRulerId.IsValid()) Owners.Add(Person.ContractRulerId);
        else Owners.Add(C.Bindings.FindRef(TEXT("owner")));
    }
    if (Selected->RequestedIrreversibleLossBps>0 && Owners.IsEmpty()) Owners.Add(C.Bindings.FindRef(TEXT("owner")));
    Out=ConsequenceAssessment(Owners,Selected->RequestedIrreversibleLossBps,Selected->MaximumOfflineLossBps,Selected->bProtectedCollapse);
    TSharedPtr<FJsonObject> Payload;
    if (!ExplorationPayload(*D,*Selected,C,Payload,Error)) return false;
    TArray<TSharedPtr<FJsonValue>> Scopes=Out->GetArrayField(TEXT("consequence_scopes"));
    if (!FOGStrategicOutcomeScope::CollectEffectConsequences(Store,Selected->Effects,C,C.Bindings.FindRef(TEXT("owner")),Payload,
        Selected->RequestedIrreversibleLossBps,Selected->MaximumOfflineLossBps,Selected->bProtectedCollapse,Scopes,Error,Host)) return false;
    Out->SetArrayField(TEXT("consequence_scopes"),Scopes); return true;
}

bool FOGWorldExplorationService::Advance(const FOGEntityId& Operation,int64 At,bool Offline,
    const FOGWorldStrategicEffectExecutor& Execute,int64& OutDue,FString& OutcomeJson,FString& Error,FOGOptionalPackageHost* Host)
{
    OutDue=-1; OutcomeJson=TEXT("{\"effects_applied\":false}");
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    TSharedPtr<FJsonObject> State; int64 Created=0,Due=-1,Sequence=0,Updated=0; UOGWorldExplorationDefinition* D=nullptr;
    if (!LoadExploration(Store,Operation,State,Created,D,Error,Host) || !Tick(State,TEXT("next_due_tick"),Due,Error) ||
        !Tick(State,TEXT("sequence"),Sequence,Error) || !Tick(State,TEXT("updated_tick"),Updated,Error)) return false;
    const auto Status=State->GetStringField(TEXT("status"));
    if (Status!=TEXT("active") && Status!=TEXT("waiting")) { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    if (At<Updated || Sequence==MAX_int64) { Error=TEXT("Exploration cannot reverse its canonical chronology."); return false; }
    if (Due>=0 && At<Due) { OutDue=Due; if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    State->RemoveField(TEXT("native_completion_pending"));
    State->RemoveField(TEXT("physical_departure_pending"));
    FOGStrategicRuleContext C; const FOGWorldExplorationOutcome* Selected=nullptr; bool Interrupted=false;
    if (!ExplorationContext(Store,*D,Operation,State,At,Offline,C,Error,Host) || !SelectExploration(Store,*D,C,Selected,Interrupted,Error)) return false;
    bool Applied=false;
    if (!Selected)
    {
        int64 Limit=-1; if (!Tick(State,TEXT("deadline_tick"),Limit,Error)) return false;
        if (Interrupted || (Limit>=0 && At>=Limit))
        {
            State->SetStringField(TEXT("status"),Interrupted?TEXT("interrupted"):TEXT("unresolved_deadline")); State->SetBoolField(TEXT("reserves_actor"),false);
            PutTick(State,TEXT("next_due_tick"),-1);
            auto P=MakeShared<FJsonObject>(); Put(P,TEXT("actor_id"),C.ActorId); Put(P,TEXT("operation_id"),Operation);
            P->SetStringField(TEXT("reason"),Interrupted?TEXT("actual_presence_or_capability_changed"):TEXT("no_authored_outcome_satisfied"));
            FOGEntityId Event; if (!Emit(Store,TEXT("world.exploration_interrupted"),C.Bindings.FindRef(TEXT("owner")),At,P,{Operation,C.ActorId,C.LocationId},Event,Error)) return false;
        }
        else
        { State->SetStringField(TEXT("status"),TEXT("waiting")); if (!ExplorationWait(Store,*D,State,At,OutDue,Error)) return false; }
    }
    else
    {
        TSharedPtr<FJsonObject> P; if (!ExplorationPayload(*D,*Selected,C,P,Error)) return false;
        const auto EventId=ExplorationId(Operation.ToString()+TEXT(":result:")+LexToString(Sequence));
        FOGWorldEvent Event; Event.EventId=EventId; Event.EventType=TEXT("world.exploration_resolved"); Event.WorldTick=At;
        Event.PrimaryEntity=C.Bindings.FindRef(TEXT("owner")); Event.RelatedEntities={Operation,C.ActorId,D->OriginLocationId,Destination(*D),C.TargetId};
        Event.RelatedEntities.Remove(FOGEntityId()); Event.bChronicleEligible=true; Event.PayloadJson=Json(P);
        if (!Store.BeginTransaction(Error)) return false;
        bool ChildOpen=true; ON_SCOPE_EXIT { if (ChildOpen) { FString Ignored; Store.RollbackTransaction(Ignored); } };
        const bool Terminal=Selected->State!=TEXT("repeat") && Selected->State!=TEXT("wait");
        if (Terminal && State->GetBoolField(TEXT("reserves_actor")))
        { auto Free=MakeShared<FJsonObject>(); Free->Values=State->Values; Free->SetBoolField(TEXT("reserves_actor"),false); if (!Store.UpsertEntity(Operation,TEXT("exploration_operation"),Created,Json(Free),Error)) return false; }
        if (!Store.AppendWorldEvent(Event,Error)) return false;
        bool Success=true; FString Failure;
        if (!Selected->Effects.IsEmpty() && (!Execute || !Execute(Selected->Effects,C,EventId,Success,Failure,Error))) return false;
        if (Success && !Selected->InjuryState.IsNone())
        {
            FOGFoundationCharacterContext Character; Character.EntityId=C.ActorId;
            if (!FOGFoundationCharacterRuntime(Store).SetInjury(Character,Selected->InjuryState,Selected->InjurySeverityBps,EventId,At,Error)) return false;
        }
        if (Success && Selected->bMoveToDestination)
        {
            bool Found=false; FOGLocationRecord Place;
            if (!Store.TryReadLocation(Destination(*D),Found,Place,Error)) return false;
            if (!Found || !Place.bPhysicallyAccessible) { Success=false; Failure=TEXT("The destination remains physically inaccessible."); }
            else
            {
                FOGWorldPresenceRecord Presence; Presence.EntityId=C.ActorId; Presence.LocationId=Destination(*D);
                Presence.LocalPosition=D->ArrivalLocalPosition; Presence.MovementContext=D->ArrivalMovementContext; Presence.UpdatedWorldTick=At;
                const TArray<TSharedPtr<FJsonValue>>* Position=nullptr;
                if (D->bRequiresNativeWitness && State->TryGetArrayField(TEXT("native_local_position"),Position) && Position->Num()==3)
                    Presence.LocalPosition=FVector((*Position)[0]->AsNumber(),(*Position)[1]->AsNumber(),(*Position)[2]->AsNumber());
                if (!FOGSharedWorldStateService(Store).UpdatePhysicalPresence(Presence,Error)) return false;
            }
        }
        if (Success && Selected->bDiscoverLocation && !FOGSharedWorldStateService(Store).RecordLocationDiscovery(
            C.Bindings.FindRef(TEXT("owner")),Destination(*D),Selected->DiscoveryLevel,At,Error,EventId)) return false;
        if (!Success)
        {
            if (!Store.RollbackTransaction(Error)) return false; ChildOpen=false;
            auto Blocked=MakeShared<FJsonObject>(); Put(Blocked,TEXT("operation_id"),Operation); Put(Blocked,TEXT("actor_id"),C.ActorId);
            Blocked->SetStringField(TEXT("reason"),Failure); Blocked->SetBoolField(TEXT("effects_applied"),false);
            Event.EventType=TEXT("world.exploration_blocked"); Event.PayloadJson=Json(Blocked);
            if (!Store.AppendWorldEvent(Event,Error) || !ExplorationWait(Store,*D,State,At,OutDue,Error)) return false;
            State->SetStringField(TEXT("status"),TEXT("waiting")); State->SetStringField(TEXT("blocked_reason"),Failure);
        }
        else
        {
            if (!Store.CommitTransaction(Error)) return false; ChildOpen=false;
            Applied=!Selected->Effects.IsEmpty() || Selected->InjurySeverityBps>0;
            Put(State,TEXT("last_result_event_id"),EventId); State->RemoveField(TEXT("blocked_reason"));
            if (Selected->bMoveToDestination)
            {
                bool Found=false; FOGWorldPresenceRecord Moved;
                if (!Store.TryReadWorldPresence(C.ActorId,Found,Moved,Error) || !Found) return false;
                Put(State,TEXT("native_handoff_event_id"),EventId);
                Put(State,TEXT("native_handoff_location_id"),Moved.LocationId);
                PutTick(State,TEXT("native_handoff_presence_tick"),Moved.UpdatedWorldTick);
                State->SetArrayField(TEXT("native_handoff_local_position"),{
                    MakeShared<FJsonValueNumber>(Moved.LocalPosition.X),MakeShared<FJsonValueNumber>(Moved.LocalPosition.Y),
                    MakeShared<FJsonValueNumber>(Moved.LocalPosition.Z)});
                State->SetStringField(TEXT("native_handoff_status"),TEXT("pending"));
                State->SetStringField(TEXT("native_handoff_blocked_reason"),
                    TEXT("Awaiting the actual controlled body's admitted destination and unique Location frame."));
            }
            if (Selected->State==TEXT("repeat"))
            {
                if (!Deadline(Store,D->OriginLocationId,At,D->RepeatLocalTicks,true,OutDue,Error)) return false;
                State->SetStringField(TEXT("status"),TEXT("active")); ExplorationTimer(State,At,D->RepeatLocalTicks,true,OutDue);
            }
            else if (Selected->State==TEXT("wait"))
            { State->SetStringField(TEXT("status"),TEXT("waiting")); if (!ExplorationWait(Store,*D,State,At,OutDue,Error)) return false; }
            else
            { State->SetStringField(TEXT("status"),Selected->State.ToString()); State->SetBoolField(TEXT("reserves_actor"),false); PutTick(State,TEXT("next_due_tick"),-1); }
        }
    }
    PutTick(State,TEXT("sequence"),Sequence+1); State->SetBoolField(TEXT("effects_applied"),Applied);
    if (!Write(Store,Operation,TEXT("exploration_operation"),State,Created,At,Error) || !Store.CommitTransaction(Error)) return false;
    Committed=true; OutcomeJson=Json(State); return true;
}

bool FOGWorldExplorationService::RefreshDeadline(const FOGEntityId& Operation,int64 At,FString& Error)
{
    TSharedPtr<FJsonObject> State; int64 Created=0;
    if (!Read(Store,Operation,TEXT("exploration_operation"),State,Created,Error)) return false;
    const auto Status=State->GetStringField(TEXT("status"));
    if (Status!=TEXT("active") && Status!=TEXT("waiting")) return true;
    if (State->HasField(TEXT("physical_departure_pending"))) return true;
    int64 Due=-1,Start=0,Duration=0,Updated=0,Sequence=0;
    if (!Tick(State,TEXT("next_due_tick"),Due,Error) || !Tick(State,TEXT("updated_tick"),Updated,Error) ||
        !Tick(State,TEXT("sequence"),Sequence,Error)) return false;
    if (At<Updated) return true;
    const auto Location=Id(State,TEXT("location_id")); bool Local=false;
    State->TryGetBoolField(TEXT("action_local_duration"),Local);
    int64 Earliest=0,Limit=-1;
    if (!Tick(State,TEXT("earliest_tick"),Earliest,Error) || !Tick(State,TEXT("deadline_tick"),Limit,Error)) return false;
    bool Changed=false;
    if (Local)
    {
        int64 Minimum=0,DeadlineDuration=0,NewEarliest=0,NewLimit=-1;
        if (!Tick(State,TEXT("action_started_tick"),Start,Error) || !Tick(State,TEXT("minimum_duration_ticks"),Minimum,Error) ||
            !Tick(State,TEXT("deadline_duration_ticks"),DeadlineDuration,Error) || !Deadline(Store,Location,Start,Minimum,true,NewEarliest,Error)) return false;
        if (DeadlineDuration>0 && !Deadline(Store,Location,Start,DeadlineDuration,true,NewLimit,Error)) return false;
        Changed=Earliest!=NewEarliest || Limit!=NewLimit; Earliest=NewEarliest; Limit=NewLimit;
        PutTick(State,TEXT("earliest_tick"),Earliest); PutTick(State,TEXT("deadline_tick"),Limit);
    }
    int64 Projected=Due;
    if (State->HasField(TEXT("native_completion_pending")))
    {
        int64 Observed=0; if (!Tick(State,TEXT("native_observed_tick"),Observed,Error)) return false;
        Projected=FMath::Max(Earliest,Observed);
    }
    else
    {
        bool TimerLocal=false; State->TryGetBoolField(TEXT("timer_local"),TimerLocal);
        if (TimerLocal)
        {
            if (!Tick(State,TEXT("timer_start_tick"),Start,Error) || !Tick(State,TEXT("timer_duration_ticks"),Duration,Error)) return false;
            if (Duration>0 && !Deadline(Store,Location,Start,Duration,true,Projected,Error)) return false;
            else if (Duration==0) Projected=Due==Start?Start:INDEX_NONE;
        }
        if (Limit>=0 && (Projected<0 || Limit<Projected)) Projected=Limit;
    }
    Changed|=Projected!=Due;
    if (!Changed) return true;
    if (Sequence==MAX_int64) { Error=TEXT("Exploration deadline identity cannot be represented."); return false; }
    PutTick(State,TEXT("sequence"),Sequence+1); PutTick(State,TEXT("next_due_tick"),Projected);
    return Store.UpsertEntity(Operation,TEXT("exploration_operation"),Created,Json(State),Error);
}

bool FOGWorldExplorationService::FindNativeHandoff(const FOGEntityId& Actor,const FOGWorldPresenceRecord& Presence,
    FOGEntityId& OutOperation,FString& Error) const
{
    OutOperation={};
    if (!Actor.IsValid() || Presence.EntityId!=Actor)
    { Error=TEXT("Native exploration handoff requires the actual actor checkpoint."); return false; }
    FExplorationContactCursor Contacts(Store,Actor,FOGContentId(),Presence.LocationId);
    for (;;)
    {
        FOGEntityId Operation;
        if (!Contacts.Next(Operation,Error)) return false;
        if (!Operation.IsValid()) break;
        TSharedPtr<FJsonObject> State; int64 Created=0;
        if (!Read(Store,Operation,TEXT("exploration_operation"),State,Created,Error)) return false;
        FString Handoff;
        if (Id(State,TEXT("actor_id"))!=Actor || !State->TryGetStringField(TEXT("native_handoff_status"),Handoff) ||
            (Handoff!=TEXT("pending") && Handoff!=TEXT("blocked")) ||
            Id(State,TEXT("native_handoff_location_id"))!=Presence.LocationId) continue;
        int64 MovedAt=0;
        const TArray<TSharedPtr<FJsonValue>>* Position=nullptr;
        if (!Tick(State,TEXT("native_handoff_presence_tick"),MovedAt,Error)) return false;
        if (MovedAt!=Presence.UpdatedWorldTick || !State->TryGetArrayField(TEXT("native_handoff_local_position"),Position) ||
            Position->Num()!=3 || FVector((*Position)[0]->AsNumber(),(*Position)[1]->AsNumber(),(*Position)[2]->AsNumber())!=Presence.LocalPosition) continue;
        bool Found=false,Moved=false; FOGWorldEvent Receipt; TSharedPtr<FJsonObject> Proof;
        if (!Store.TryReadWorldEvent(Id(State,TEXT("native_handoff_event_id")),Found,Receipt,Error)) return false;
        if (!Found || Receipt.EventType!=TEXT("world.exploration_resolved") || Receipt.WorldTick!=MovedAt ||
            Receipt.PrimaryEntity!=Id(State,TEXT("owner_id")) || !Receipt.RelatedEntities.Contains(Actor) ||
            !Receipt.RelatedEntities.Contains(Operation) || !Parse(Receipt.PayloadJson,Proof,Error) ||
            !Proof->TryGetBoolField(TEXT("moved_to_destination"),Moved) || !Moved ||
            Id(Proof,TEXT("actor_id"))!=Actor || Id(Proof,TEXT("operation_id"))!=Operation ||
            Id(Proof,TEXT("destination_location_id"))!=Presence.LocationId)
        { Error=TEXT("Native destination handoff has lost its exact committed exploration movement evidence."); return false; }
        if (OutOperation.IsValid())
        { Error=TEXT("Multiple exploration results claim this exact physical handoff checkpoint."); return false; }
        OutOperation=Operation;
    }
    return true;
}

bool FOGWorldExplorationService::RecordNativeHandoff(const FOGEntityId& Operation,const FOGEntityId& Actor,
    bool Placed,const FString& BlockedReason,int64 At,FString& Error)
{
    if (!Operation.IsValid() || !Actor.IsValid() || At<0 || (!Placed && BlockedReason.IsEmpty()))
    { Error=TEXT("Native exploration handoff needs its actual result or concrete residency blocker."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    bool Found=false; FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Actor,Found,Presence,Error)) return false;
    if (!Found || Presence.UpdatedWorldTick>At)
    { Error=TEXT("The handoff actor has no current causal canonical presence."); return false; }
    FOGEntityId Pending;
    if (!FindNativeHandoff(Actor,Presence,Pending,Error)) return false;
    if (Pending!=Operation)
    { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    TSharedPtr<FJsonObject> State; int64 Created=0;
    if (!Read(Store,Operation,TEXT("exploration_operation"),State,Created,Error)) return false;
    const FString Status=Placed?TEXT("placed"):TEXT("blocked");
    FString PriorStatus,PriorReason;
    State->TryGetStringField(TEXT("native_handoff_status"),PriorStatus);
    State->TryGetStringField(TEXT("native_handoff_blocked_reason"),PriorReason);
    if (PriorStatus==Status && (Placed || PriorReason==BlockedReason))
    { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    State->SetStringField(TEXT("native_handoff_status"),Status);
    PutTick(State,TEXT("native_handoff_tick"),At);
    if (Placed) State->RemoveField(TEXT("native_handoff_blocked_reason"));
    else State->SetStringField(TEXT("native_handoff_blocked_reason"),BlockedReason);
    auto Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("operation_id"),Operation);
    Put(Payload,TEXT("actor_id"),Actor); Put(Payload,TEXT("location_id"),Presence.LocationId);
    Put(Payload,TEXT("cause_event_id"),Id(State,TEXT("native_handoff_event_id")));
    Payload->SetStringField(TEXT("status"),Status);
    if (!Placed) Payload->SetStringField(TEXT("reason"),BlockedReason);
    Payload->SetBoolField(TEXT("effects_applied"),false);
    FOGWorldEvent Event; Event.EventId=FOGEntityId::NewId(); Event.EventType=TEXT("world.exploration_native_handoff");
    Event.PrimaryEntity=Id(State,TEXT("owner_id")); Event.RelatedEntities={Operation,Actor,Presence.LocationId};
    Event.WorldTick=At; Event.PayloadJson=Json(Payload);
    if (!Store.AppendWorldEvent(Event,Error) || !Write(Store,Operation,TEXT("exploration_operation"),State,Created,At,Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed=true; return true;
}

bool FOGWorldExplorationService::AdmitNativeContact(const FOGEntityId& Owner,const FOGEntityId& Actor,const FOGContentId& Definition,
    const FOGEntityId& ContactLocation,const FVector& MeasuredPosition,bool Arrival,int64 At,
    FOGEntityId& OutOperation,FString& Error,FOGOptionalPackageHost* Host)
{
    OutOperation={}; auto* Library=UOGDefinitionLibrary::Get();
    auto* D=Library?Cast<UOGWorldExplorationDefinition>(Library->Resolve(UOGWorldExplorationDefinition::SystemId(),Definition)):nullptr;
    if (!D || !D->ValidateDefinition(Error) || !MeasuredPosition.IsFinite() ||
        ContactLocation!=(Arrival?Destination(*D):D->OriginLocationId))
    { if (Error.IsEmpty()) Error=TEXT("Measured exploration contact does not match the actual authored location."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    FExplorationContactCursor Contacts(Store,Actor,Definition,FOGEntityId());
    TSharedPtr<FJsonObject> State; int64 Created=0;
    for (;;)
    {
        FOGEntityId Candidate;
        if (!Contacts.Next(Candidate,Error)) return false;
        if (!Candidate.IsValid()) break;
        TSharedPtr<FJsonObject> Current; int64 Creation=0;
        if (!Read(Store,Candidate,TEXT("exploration_operation"),Current,Creation,Error)) return false;
        const auto Status=Current->GetStringField(TEXT("status"));
        if ((Status!=TEXT("active") && Status!=TEXT("waiting")) || Id(Current,TEXT("actor_id"))!=Actor ||
            Id(Current,TEXT("owner_id"))!=Owner || Current->GetStringField(TEXT("definition_id"))!=Definition.ToString()) continue;
        if (OutOperation.IsValid()) { Error=TEXT("More than one pending action claims this exact native exploration contact."); return false; }
        OutOperation=Candidate; State=Current; Created=Creation;
    }
    if (Arrival && !OutOperation.IsValid()) { Error=TEXT("Native arrival has no actual admitted journey to complete."); return false; }
    if (!Arrival && OutOperation.IsValid())
    {
        bool Departed=false; State->TryGetBoolField(TEXT("native_departed"),Departed);
        if (!Departed) { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
        int64 Earliest=0,Limit=-1;
        if (!Deadline(Store,D->OriginLocationId,At,D->DurationTicks,D->bLocalDuration,Earliest,Error)) return false;
        if (D->DeadlineTicks>0 && !Deadline(Store,D->OriginLocationId,At,D->DeadlineTicks,D->bLocalDuration,Limit,Error)) return false;
        PutTick(State,TEXT("action_started_tick"),At); PutTick(State,TEXT("earliest_tick"),Earliest); PutTick(State,TEXT("deadline_tick"),Limit);
        State->SetBoolField(TEXT("native_departed"),false); State->RemoveField(TEXT("physical_departure_pending"));
    }
    FOGWorldEvent Observation; Observation.EventId=FOGEntityId::NewId(); Observation.EventType=TEXT("world.exploration_observed");
    Observation.PrimaryEntity=Owner; Observation.WorldTick=At; Observation.RelatedEntities={Actor,ContactLocation}; Observation.bChronicleEligible=true;
    auto P=MakeShared<FJsonObject>(); Put(P,TEXT("actor_id"),Actor); Put(P,TEXT("location_id"),ContactLocation);
    P->SetStringField(TEXT("definition_id"),Definition.ToString()); P->SetStringField(TEXT("contact"),Arrival?TEXT("arrival"):TEXT("origin"));
    TArray<TSharedPtr<FJsonValue>> Position={MakeShared<FJsonValueNumber>(MeasuredPosition.X),MakeShared<FJsonValueNumber>(MeasuredPosition.Y),MakeShared<FJsonValueNumber>(MeasuredPosition.Z)};
    P->SetArrayField(TEXT("local_position"),Position); if (OutOperation.IsValid()) Put(P,TEXT("operation_id"),OutOperation);
    Observation.PayloadJson=Json(P);
    if (!Store.AppendWorldEvent(Observation,Error)) return false;
    if (!OutOperation.IsValid())
    {
        FOGWorldExplorationRequest Request; Request.RequestId=ExplorationId(Observation.EventId.ToString()+TEXT(":request"));
        Request.OwnerId=Owner; Request.ActorId=Actor; Request.DefinitionId=Definition; Request.CauseEventId=Observation.EventId;
        int64 Due=-1;
        if (!Begin(Request,At,OutOperation,Due,Error,Host) || !Read(Store,OutOperation,TEXT("exploration_operation"),State,Created,Error)) return false;
    }
    if (Arrival || Destination(*D)==ContactLocation)
    {
        int64 Earliest=0,Sequence=0;
        if (!Tick(State,TEXT("earliest_tick"),Earliest,Error) || !Tick(State,TEXT("sequence"),Sequence,Error) || Sequence==MAX_int64) return false;
        Put(State,TEXT("native_witness_id"),Observation.EventId); State->SetArrayField(TEXT("native_local_position"),Position);
        PutTick(State,TEXT("native_observed_tick"),At); State->SetBoolField(TEXT("native_completion_pending"),true);
        PutTick(State,TEXT("next_due_tick"),FMath::Max(At,Earliest)); PutTick(State,TEXT("sequence"),Sequence+1);
        if (!Write(Store,OutOperation,TEXT("exploration_operation"),State,Created,At,Error)) return false;
    }
    if (!Store.CommitTransaction(Error)) return false;
    Committed=true; return true;
}

bool FOGWorldExplorationService::DepartNativeContact(const FOGEntityId& Actor,const FOGContentId& Definition,
    const FOGEntityId& Location,int64 At,FString& Error)
{
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* D=Library?Cast<UOGWorldExplorationDefinition>(Library->Resolve(UOGWorldExplorationDefinition::SystemId(),Definition)):nullptr;
    if (!D) { Error=TEXT("The departed physical exploration source is unavailable."); return false; }
    if (!D->bRequiresContinuousNativeContact && D->ActionKind!=TEXT("exposure")) return true;
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    FExplorationContactCursor Contacts(Store,Actor,Definition,FOGEntityId());
    for (;;)
    {
        FOGEntityId Operation;
        if (!Contacts.Next(Operation,Error)) return false;
        if (!Operation.IsValid()) break;
        TSharedPtr<FJsonObject> State; int64 Created=0,Sequence=0,Updated=0;
        if (!Read(Store,Operation,TEXT("exploration_operation"),State,Created,Error)) return false;
        const auto Status=State->GetStringField(TEXT("status"));
        if ((Status!=TEXT("active") && Status!=TEXT("waiting")) || Id(State,TEXT("actor_id"))!=Actor ||
            State->GetStringField(TEXT("definition_id"))!=Definition.ToString() || Id(State,TEXT("location_id"))!=Location) continue;
        if (!Tick(State,TEXT("sequence"),Sequence,Error) || !Tick(State,TEXT("updated_tick"),Updated,Error) || At<Updated || Sequence==MAX_int64) return false;
        bool AlreadyDeparted=false; State->TryGetBoolField(TEXT("native_departed"),AlreadyDeparted);
        if (AlreadyDeparted) continue;
        auto P=MakeShared<FJsonObject>(); Put(P,TEXT("actor_id"),Actor); Put(P,TEXT("operation_id"),Operation); Put(P,TEXT("location_id"),Location);
        P->SetStringField(TEXT("definition_id"),Definition.ToString()); FOGEntityId Receipt;
        if (!Emit(Store,TEXT("world.exploration_departed"),Id(State,TEXT("owner_id")),At,P,{Actor,Operation,Location},Receipt,Error)) return false;
        State->SetBoolField(TEXT("native_departed"),true); Put(State,TEXT("departure_receipt_id"),Receipt);
        State->SetBoolField(TEXT("physical_departure_pending"),true); PutTick(State,TEXT("next_due_tick"),At); PutTick(State,TEXT("sequence"),Sequence+1);
        if (!Write(Store,Operation,TEXT("exploration_operation"),State,Created,At,Error)) return false;
    }
    if (!Store.CommitTransaction(Error)) return false;
    Committed=true; return true;
}
