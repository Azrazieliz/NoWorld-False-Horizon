#include "OGDispatchJourney.h"

#include "Misc/SecureHash.h"
#include "Events/OGWorldEvent.h"
#include "Runtime/OGFoundationWorldSimulationRuntime.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGWorldSurface.h"
#include "World/OGWorldDirectorService.h"
#include "OGDispatchAuthored.h"
#include "OGMilitaryLogisticsInternal.h"
#include "OGWorldLandmark.h"
#include "World/OGWorldExplorationService.h"

namespace OGJourney
{
using namespace OGMilitaryLogistics;

bool Fail(FString& Error,const TCHAR* Message) { Error=Message; return false; }

FOGEntityId StableId(const FString& Key)
{
    FGuid Value;
    FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,Value);
    return FOGEntityId(Value);
}

FOGEntityId Ticket(const FOGEntityId& Order,const FOGEntityId& Member,bool Returning)
{
    return StableId(Order.ToString()+TEXT(":journey:")+Member.ToString()+(Returning?TEXT(":in"):TEXT(":out")));
}

struct FItinerary
{
    FOGEntityId Issuance,Origin;
    TArray<TSharedPtr<FJsonObject>> Seats;
};

bool Load(IOGWorldStore& Store,const FOGDispatchRecord& Order,FItinerary& Out,FString& Error)
{
    Out={};
    if (Order.Type==EOGDispatchType::Gathering) return true;
    TSharedPtr<FJsonObject> Envelope,Plan; FString Text;
    if (!Parse(Order.AbortPolicyJson,Envelope,Error) ||
        !Envelope->TryGetStringField(TEXT("authored_plan"),Text) || !Parse(Text,Plan,Error)) return false;
    if (!Plan->HasField(TEXT("journey_v1"))) return true;
    FOGWorldDirectorScheduleRecord Schedule; FOGWorldEvent Issued;
    if (!OGDispatchAuthored::ReadIssuance(Store,Order,Schedule,Error,&Issued)) return false;
    TSharedPtr<FJsonObject> Receipt; FString Original;
    const TArray<TSharedPtr<FJsonValue>>* Seats=nullptr;
    Out.Origin=Id(Plan,TEXT("origin")); Out.Issuance=Issued.EventId;
    if (!Out.Issuance.IsValid() || !Out.Origin.IsValid() || Id(Plan,TEXT("target"))!=Order.TargetEntityId ||
        !Parse(Issued.PayloadJson,Receipt,Error) || !Receipt->TryGetStringField(TEXT("journey_contract"),Original) ||
        !Original.Equals(Text,ESearchCase::CaseSensitive) || !Plan->TryGetArrayField(TEXT("journey_v1"),Seats) ||
        !Seats || Seats->IsEmpty() || Seats->Num()!=Order.ParticipantEntityIds.Num())
        return Fail(Error,TEXT("The journey no longer matches its issued terms and ordered party."));
    for (int32 Index=0;Index<Seats->Num();++Index)
    {
        const auto& Value=(*Seats)[Index];
        if (!Value || Value->Type!=EJson::Object || Id(Value->AsObject(),TEXT("actor_id"))!=Order.ParticipantEntityIds[Index])
            return Fail(Error,TEXT("The actor assigned to a journey seat has changed."));
        Out.Seats.Add(Value->AsObject());
    }
    return true;
}

struct FPassage
{
    FOGEntityId Operation,Receipt,Actor;
    TSharedPtr<FJsonObject> State;
    int64 Start=0,Arrival=-1;
    bool bActive=false,bArrived=false,bPresent=false,bPlaced=false,bBlocked=false;
};

bool Match(const TSharedPtr<FJsonObject>& State,const FOGDispatchRecord& Order,
    const TSharedPtr<FJsonObject>& Terms,const FOGEntityId& Actor,const FOGEntityId& Request,
    const FOGEntityId& Cause,const FOGEntityId& From,const FOGEntityId& To,bool Back)
{
    bool Returning=false; FString Definition,Fingerprint,Contract,Hash;
    return State && Terms && Id(State,TEXT("request_id"))==Request && Id(State,TEXT("owner_id"))==Order.OwnerEntityId &&
        Id(State,TEXT("actor_id"))==Actor && Id(State,TEXT("dispatch_id"))==Order.DispatchId &&
        Id(State,TEXT("cause_event_id"))==Cause && Id(State,TEXT("location_id"))==From &&
        Id(State,TEXT("destination_location_id"))==To && Id(State,TEXT("target_id"))==To &&
        State->TryGetBoolField(TEXT("dispatch_homeward"),Returning) && Returning==Back &&
        State->TryGetStringField(TEXT("definition_id"),Definition) && Terms->TryGetStringField(TEXT("definition_id"),Contract) &&
        State->TryGetStringField(TEXT("definition_fingerprint"),Fingerprint) &&
        Terms->TryGetStringField(TEXT("fingerprint"),Hash) && Definition==Contract && Fingerprint==Hash;
}

bool Passage(IOGWorldStore& Store,const FOGDispatchRecord& Order,const FItinerary& Journey,
    const TSharedPtr<FJsonObject>& Seat,bool Back,int64 At,FPassage& Out,FString& Error)
{
    Out={}; Out.Actor=Id(Seat,TEXT("actor_id"));
    const auto Request=Ticket(Order.DispatchId,Out.Actor,Back);
    const auto From=Back?Order.TargetEntityId:Journey.Origin;
    const auto To=Back?Journey.Origin:Order.TargetEntityId;
    bool Found=false;
    FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Out.Actor,Found,Presence,Error)) return false;
    Out.bPresent=Found && Presence.EntityId==Out.Actor && Presence.LocationId==To &&
        Presence.UpdatedWorldTick>=0 && Presence.UpdatedWorldTick<=At;
    FOGWorldEvent Start;
    if (!Store.TryReadWorldEvent(Request,Found,Start,Error)) return false;
    if (!Found) return Back || Fail(Error,TEXT("This Dispatch lost an outward crossing receipt."));
    Out.Operation=StableId(Request.ToString()+TEXT(":exploration"));
    TSharedPtr<FJsonObject> Original;
    const TSharedPtr<FJsonObject>* Terms=nullptr;
    if (!Seat->TryGetObjectField(Back?TEXT("homeward"):TEXT("outward"),Terms) || !Terms || !Terms->IsValid() ||
        !Parse(Start.PayloadJson,Original,Error) || !Read(Store,Out.Operation,TEXT("exploration_operation"),Out.State,Out.Start,Error))
        return false;
    const auto Cause=Id(Original,TEXT("cause_event_id"));
    if (Start.EventId!=Request || Start.EventType!=TEXT("world.exploration_started") ||
        Start.WorldTick!=Out.Start || Start.WorldTick>At || Start.WorldTick<Order.StartWorldTick ||
        Start.WorldTick>=Order.ResolveWorldTick || Start.PrimaryEntity!=Order.OwnerEntityId ||
        !Start.RelatedEntities.Contains(Out.Operation) || !Start.RelatedEntities.Contains(Out.Actor) ||
        !Start.RelatedEntities.Contains(From) || !Start.RelatedEntities.Contains(To) ||
        !Start.RelatedEntities.Contains(Order.DispatchId) || !Start.RelatedEntities.Contains(Cause) ||
        !Match(Original,Order,*Terms,Out.Actor,Request,Cause,From,To,Back) ||
        !Match(Out.State,Order,*Terms,Out.Actor,Request,Cause,From,To,Back))
        return Fail(Error,TEXT("The retained traversal is not this order's issued passage."));
    if (!Back && (Cause!=Journey.Issuance || Start.WorldTick!=Order.StartWorldTick))
        return Fail(Error,TEXT("The outward passage does not come from this assignment."));
    if (Back)
    {
        FOGWorldEvent Instruction; TSharedPtr<FJsonObject> Proof;
        if (!Store.TryReadWorldEvent(Cause,Found,Instruction,Error)) return false;
        if (!Found || Instruction.EventId!=Cause || Instruction.WorldTick!=Out.Start ||
            Instruction.PrimaryEntity!=Order.OwnerEntityId || !Instruction.RelatedEntities.Contains(Order.DispatchId) ||
            !Instruction.RelatedEntities.Contains(Out.Actor) || !Parse(Instruction.PayloadJson,Proof,Error) ||
            Id(Proof,TEXT("dispatch_id"))!=Order.DispatchId ||
            (Instruction.EventType!=TEXT("dispatch.return_ordered") && Instruction.EventType!=TEXT("world.strategic_resolved")))
            return Fail(Error,TEXT("The return instruction does not belong to this order."));
    }
    FString Status;
    if (!Out.State->TryGetStringField(TEXT("status"),Status)) return false;
    Out.bActive=Status==TEXT("active") || Status==TEXT("waiting");
    if (Status!=TEXT("completed")) return true;
    Out.Receipt=Id(Out.State,TEXT("last_result_event_id"));
    FOGWorldEvent Event; TSharedPtr<FJsonObject> Payload; bool Moved=false;
    if (!Store.TryReadWorldEvent(Out.Receipt,Found,Event,Error)) return false;
    if (!Found || Event.EventId!=Out.Receipt || Event.EventType!=TEXT("world.exploration_resolved") ||
        Event.PrimaryEntity!=Order.OwnerEntityId || Event.WorldTick<Out.Start || Event.WorldTick>At ||
        Event.WorldTick>=Order.ResolveWorldTick || !Event.RelatedEntities.Contains(Out.Operation) ||
        !Event.RelatedEntities.Contains(From) || !Event.RelatedEntities.Contains(To) ||
        !Event.RelatedEntities.Contains(Out.Actor) || !Event.RelatedEntities.Contains(Order.DispatchId) ||
        !Parse(Event.PayloadJson,Payload,Error) || Id(Payload,TEXT("actor_id"))!=Out.Actor ||
        Id(Payload,TEXT("operation_id"))!=Out.Operation || Id(Payload,TEXT("dispatch_id"))!=Order.DispatchId ||
        Id(Payload,TEXT("origin_location_id"))!=From || Id(Payload,TEXT("destination_location_id"))!=To ||
        Id(Payload,TEXT("cause_event_id"))!=Cause || Payload->GetStringField(TEXT("state"))!=TEXT("completed") ||
        Payload->GetStringField(TEXT("definition_id"))!=(*Terms)->GetStringField(TEXT("definition_id")) ||
        !Payload->TryGetBoolField(TEXT("moved_to_destination"),Moved))
        return Fail(Error,TEXT("The crossing completion cannot prove this participant's movement."));
    if (!Moved) return true;
    FString Handoff; int64 MovedAt=0;
    if (Id(Out.State,TEXT("native_handoff_event_id"))!=Out.Receipt ||
        Id(Out.State,TEXT("native_handoff_location_id"))!=To ||
        !Tick(Out.State,TEXT("native_handoff_presence_tick"),MovedAt,Error) || MovedAt!=Event.WorldTick ||
        !Out.State->TryGetStringField(TEXT("native_handoff_status"),Handoff))
        return Fail(Error,TEXT("The journey lost its destination handoff."));
    Out.bArrived=true; Out.Arrival=Event.WorldTick; Out.bPresent&=Presence.UpdatedWorldTick>=Event.WorldTick;
    if (Handoff!=TEXT("pending"))
    {
        FOGWorldEvent Placement; TSharedPtr<FJsonObject> Observed; int64 ObservedAt=0;
        const auto Proof=Id(Out.State,TEXT("native_handoff_receipt_id"));
        if (!Store.TryReadWorldEvent(Proof,Found,Placement,Error)) return false;
        if (!Found || Placement.EventId!=Proof || Placement.EventType!=TEXT("world.exploration_native_handoff") ||
            Placement.PrimaryEntity!=Order.OwnerEntityId || !Placement.RelatedEntities.Contains(Out.Actor) ||
            !Placement.RelatedEntities.Contains(Order.DispatchId) || !Placement.RelatedEntities.Contains(Out.Operation) ||
            !Placement.RelatedEntities.Contains(To) || !Tick(Out.State,TEXT("native_handoff_tick"),ObservedAt,Error) ||
            ObservedAt!=Placement.WorldTick || ObservedAt<Event.WorldTick ||
            !Parse(Placement.PayloadJson,Observed,Error) || Id(Observed,TEXT("cause_event_id"))!=Out.Receipt ||
            Id(Observed,TEXT("operation_id"))!=Out.Operation || Id(Observed,TEXT("actor_id"))!=Out.Actor ||
            Id(Observed,TEXT("location_id"))!=To || Id(Observed,TEXT("dispatch_id"))!=Order.DispatchId ||
            Observed->GetStringField(TEXT("status"))!=Handoff || (Handoff!=TEXT("placed") && Handoff!=TEXT("blocked")))
            return Fail(Error,TEXT("The crossing's physical placement does not match its actual handoff receipt."));
        if (ObservedAt<=At) { Out.bPlaced=Handoff==TEXT("placed"); Out.bBlocked=Handoff==TEXT("blocked"); }
    }
    return true;
}

bool Interrupt(IOGWorldStore& Store,const FOGDispatchRecord& Order,const FPassage& Leg,
    const FOGEntityId& Cause,int64 At,FString& Error)
{
    if (!Leg.bActive) return true;
    int64 Updated=0,Sequence=0;
    if (!Tick(Leg.State,TEXT("updated_tick"),Updated,Error) || Updated>At ||
        !Tick(Leg.State,TEXT("sequence"),Sequence,Error) || Sequence<0 || Sequence==MAX_int64) return false;
    auto P=MakeShared<FJsonObject>(); Put(P,TEXT("actor_id"),Leg.Actor); Put(P,TEXT("operation_id"),Leg.Operation);
    Put(P,TEXT("dispatch_id"),Order.DispatchId); Put(P,TEXT("cause_event_id"),Cause);
    P->SetStringField(TEXT("reason"),At>=Order.ResolveWorldTick?TEXT("assignment_elapsed"):TEXT("assignment_withdrawn"));
    FOGEntityId Event;
    if (!Emit(Store,TEXT("world.exploration_interrupted"),Order.OwnerEntityId,At,P,
        {Leg.Operation,Leg.Actor,Order.DispatchId,Cause},Event,Error)) return false;
    Leg.State->SetStringField(TEXT("status"),TEXT("interrupted")); Leg.State->SetBoolField(TEXT("reserves_actor"),false);
    Put(Leg.State,TEXT("interruption_receipt_id"),Event);
    PutTick(Leg.State,TEXT("sequence"),Sequence+1); PutTick(Leg.State,TEXT("next_due_tick"),-1);
    Leg.State->RemoveField(TEXT("native_completion_pending")); Leg.State->RemoveField(TEXT("physical_departure_pending"));
    return Write(Store,Leg.Operation,TEXT("exploration_operation"),Leg.State,Leg.Start,At,Error);
}
}

bool FOGDispatchJourney::Board(IOGWorldStore& Store,const FOGDispatchRecord& Order,const TSharedPtr<FJsonObject>& Seat,
    const FOGEntityId& Cause,int64 At,bool Returning,FString& Blocked,FString& Error)
{
    using namespace OGJourney;
    Blocked.Reset();
    const TSharedPtr<FJsonObject>* Terms=nullptr;
    if (!Seat->TryGetObjectField(Returning?TEXT("homeward"):TEXT("outward"),Terms) || !Terms || !Terms->IsValid()) return false;
    FOGDispatchPassage Permit;
    Permit.DispatchId=Order.DispatchId; Permit.bReturning=Returning;
    FOGWorldExplorationRequest Request;
    Request.OwnerId=Order.OwnerEntityId; Request.ActorId=Id(Seat,TEXT("actor_id")); Request.CauseEventId=Cause;
    Request.RequestId=Ticket(Order.DispatchId,Request.ActorId,Returning);
    FString Definition;
    if (!(*Terms)->TryGetStringField(TEXT("definition_id"),Definition) ||
        !(*Terms)->TryGetStringField(TEXT("fingerprint"),Permit.Fingerprint)) return false;
    Request.DefinitionId=FOGContentId(Definition);
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Crossing=Library?Cast<UOGWorldExplorationDefinition>(Library->Resolve(
        UOGWorldExplorationDefinition::SystemId(),Request.DefinitionId)):nullptr;
    FString Installed;
    if (!Crossing || !OGWorldLandmark::Fingerprint(*Crossing,Installed,Error) || Installed!=Permit.Fingerprint)
    {
        if (!Error.IsEmpty()) return false;
        Blocked=TEXT("The exact passage is not currently installed."); return true;
    }
    Request.TargetId=Crossing->DestinationLocationId;
    if (Returning)
    {
        // Admission can fail lawfully if reserves changed. Never let a failed
        // return retroactively undo a paid departure or an earned milestone.
        const TArray<TSharedPtr<FJsonValue>>* Fares=nullptr;
        if (!(*Terms)->TryGetArrayField(TEXT("costs"),Fares) || !Fares) return false;
        TMap<FOGContentId,int64> Required;
        for (const auto& Value:*Fares)
        {
            const auto Fare=Value->AsObject(); int64 Amount=0;
            if (!Fare || !Tick(Fare,TEXT("amount"),Amount,Error) || Amount<=0) return false;
            int64& Total=Required.FindOrAdd(FOGContentId(Fare->GetStringField(TEXT("resource"))));
            if (Total>MAX_int64-Amount) return false;
            Total+=Amount;
        }
        for (const auto& Pair:Required)
        {
            bool Found=false; int64 Balance=0;
            if (!Store.TryReadResourceBalance(Order.OwnerEntityId,Pair.Key,Found,Balance,Error,At)) return false;
            if (!Found || Balance<Pair.Value)
            { Blocked=TEXT("Return fare unavailable."); return true; }
        }
    }
    int64 Due=-1; FOGEntityId Operation;
    if (!FOGWorldExplorationService(Store).BeginAt(Request,At,Operation,Due,Error,nullptr,nullptr,&Permit))
    {
        if (Permit.Blocked.IsEmpty() || !Error.IsEmpty()) return false;
        Blocked=MoveTemp(Permit.Blocked); return true;
    }
    return Operation==StableId(Request.RequestId.ToString()+TEXT(":exploration")) ||
        Fail(Error,TEXT("The wrong journey was admitted."));
}

bool FOGDispatchJourney::Depart(IOGWorldStore& Store,const FOGEntityId& OrderId,const FOGEntityId& Issuance,
    int64 At,FString& Error)
{
    using namespace OGJourney;
    bool Found=false; FOGDispatchRecord Order; FItinerary Journey;
    if (!Store.IsWriteTransactionActive() || !Store.TryReadDispatch(OrderId,Found,Order,Error) || !Found ||
        Order.Status!=EOGDispatchStatus::Active || Order.StartWorldTick!=At ||
        !Load(Store,Order,Journey,Error) || Journey.Seats.IsEmpty() || Journey.Issuance!=Issuance) return false;
    for (const auto& Seat:Journey.Seats)
    {
        const auto Actor=Id(Seat,TEXT("actor_id"));
        const TArray<TSharedPtr<FJsonValue>>* Cargo=nullptr;
        if (!Seat->TryGetArrayField(TEXT("supplies"),Cargo) || !Cargo) return false;
        for (const auto& Value:*Cargo)
        {
            const auto Supply=Value->AsObject(); int64 Amount=0,Held=0,Remaining=0;
            if (!Supply || !Tick(Supply,TEXT("amount"),Amount,Error) || Amount<=0) return false;
            const FOGContentId Resource(Supply->GetStringField(TEXT("resource")));
            if (!Store.TryReadResourceBalance(Journey.Origin,Resource,Found,Remaining,Error,At) || !Found ||
                !Store.TryReadResourceBalance(Actor,Resource,Found,Held,Error,At)) return false;
            if (!Found) Held=0;
            if (Remaining<Amount || Held<0 || Held>MAX_int64-Amount || Actor==Journey.Origin)
                return Fail(Error,TEXT("The party's carrying capacity or the issuing holding's stock changed before departure."));
            if (!Store.SetResourceBalance(Journey.Origin,Resource,Remaining-Amount,Error,At) ||
                !Store.SetResourceBalance(Actor,Resource,Held+Amount,Error,At)) return false;
        }
        FString Blocked;
        if (!Board(Store,Order,Seat,Issuance,At,false,Blocked,Error)) return false;
        if (!Blocked.IsEmpty()) { Error=MoveTemp(Blocked); return false; }
    }
    return true;
}

bool FOGDispatchJourney::CheckOperation(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& State,
    const FOGEntityId& Operation,int64 At,bool& Current,FString& Error)
{
    using namespace OGJourney;
    Current=false;
    bool Found=false,Back=false; FOGDispatchRecord Order; FItinerary Journey;
    if (!Store.TryReadDispatch(Id(State,TEXT("dispatch_id")),Found,Order,Error) || !Found ||
        !State->TryGetBoolField(TEXT("dispatch_homeward"),Back) || !Load(Store,Order,Journey,Error)) return false;
    const int32 Index=Order.ParticipantEntityIds.IndexOfByKey(Id(State,TEXT("actor_id")));
    FPassage Leg;
    if (!Journey.Seats.IsValidIndex(Index) || !Passage(Store,Order,Journey,Journey.Seats[Index],Back,At,Leg,Error) ||
        Leg.Operation!=Operation || !Leg.bActive) return Fail(Error,TEXT("This crossing has lost its active Dispatch authority."));
    Current=Order.Status==EOGDispatchStatus::Active && At<Order.ResolveWorldTick;
    return true;
}

bool FOGDispatchJourney::AtObjective(IOGWorldStore& Store,const FOGDispatchRecord& Order,
    const TSharedPtr<FJsonObject>& Plan,int64 At,bool& Present,TArray<FOGEntityId>& Arrivals,FString& Error)
{
    using namespace OGJourney;
    Arrivals.Reset(); Present=true;
    if (!Plan->HasField(TEXT("journey_v1"))) return true;
    FItinerary Journey;
    if (!Load(Store,Order,Journey,Error) || Journey.Seats.IsEmpty()) return false;
    for (const auto& Seat:Journey.Seats)
    {
        FPassage Leg;
        if (!Passage(Store,Order,Journey,Seat,false,At,Leg,Error)) return false;
        if (!Leg.bArrived || !Leg.bPresent || Leg.bBlocked) Present=false;
        else Arrivals.Add(Leg.Receipt);
    }
    return true;
}

bool FOGDispatchJourney::ReadNavigation(IOGWorldStore& Store,const FOGWorldPresenceRecord& Presence,
    int64 At,FOGDispatchNavigation& Out,FString& Error)
{
    using namespace OGJourney;
    Out={};
    FOGEntityId After;
    do
    {
        TArray<FOGEntityId> Operations; FOGEntityId Next;
        if (!Store.ListActiveDispatchPassages(Presence.EntityId,After,8,Operations,Next,Error)) return false;
        for (const auto& Operation:Operations)
        {
            TSharedPtr<FJsonObject> State; int64 Created=0;
            if (!Read(Store,Operation,TEXT("exploration_operation"),State,Created,Error)) return false;
            if (Id(State,TEXT("actor_id"))!=Presence.EntityId || Id(State,TEXT("location_id"))!=Presence.LocationId ||
                !Id(State,TEXT("dispatch_id")).IsValid() || Created>At) continue;
            const auto Status=State->GetStringField(TEXT("status"));
            if (Status!=TEXT("active") && Status!=TEXT("waiting")) continue;
            bool Current=false,Allowed=false;
            if (!CheckOperation(Store,State,Operation,At,Current,Error)) return false;
            if (!Current) continue;
            const auto Owner=Id(State,TEXT("owner_id"));
            if (!FOGCharacterWorldStateService(Store).CanCommandIndividual(Owner,Presence.EntityId,At,NAME_None,Allowed,Error)) return false;
            if (!Allowed) continue;
            if (Out.Operation.IsValid()) return Fail(Error,TEXT("Multiple active Dispatch crossings claim this traveler."));
            const auto Destination=Id(State,TEXT("destination_location_id"));
            FOGWorldSiteGround From,To;
            if (!FOGWorldSurfaceService::ReadSupportAt(Store,Presence.LocationId,At,From,Error) ||
                !FOGWorldSurfaceService::ReadSupportAt(Store,Destination,At,To,Error)) return false;
            if (!From.CanRealize() || !To.CanRealize()) continue;
            FOGDispatchNavigation Navigation;
            Navigation.Owner=Owner; Navigation.Order=Id(State,TEXT("dispatch_id")); Navigation.Operation=Operation;
            Navigation.Action=FOGContentId(State->GetStringField(TEXT("definition_id"))); Navigation.Destination=Destination;
            if (!Tick(State,TEXT("earliest_tick"),Navigation.Earliest,Error) ||
                !State->TryGetStringField(TEXT("definition_fingerprint"),Navigation.Fingerprint)) return false;
            if (State->HasField(TEXT("native_observed_tick")) &&
                !Tick(State,TEXT("native_observed_tick"),Navigation.LastObserved,Error)) return false;
            Navigation.bObservationPending=State->HasField(TEXT("native_completion_pending"));
            auto* Library=UOGDefinitionLibrary::Get();
            const auto* Definition=Library?Cast<UOGWorldExplorationDefinition>(Library->Resolve(
                UOGWorldExplorationDefinition::SystemId(),Navigation.Action)):nullptr;
            if (!Definition) continue;
            FString Fingerprint;
            if (!OGWorldLandmark::Fingerprint(*Definition,Fingerprint,Error)) return false;
            if (Fingerprint!=Navigation.Fingerprint || Definition->OriginLocationId!=Presence.LocationId ||
                Definition->DestinationLocationId!=Destination || Definition->ArrivalMovementContext!=Presence.MovementContext) continue;
            Out=MoveTemp(Navigation);
        }
        if (Next.IsValid() && (Operations.IsEmpty() || Next!=Operations.Last() ||
            (After.IsValid() && Next.ToString()<=After.ToString())))
            return Fail(Error,TEXT("Active crossing discovery did not advance."));
        After=Next;
    } while (After.IsValid());
    return true;
}

bool FOGDispatchJourney::VerifyMilestones(IOGWorldStore& Store,const FOGDispatchRecord& Order,
    const TSharedRef<FJsonObject>& Verified,int64 At,FString& Error)
{
    using namespace OGJourney;
    TArray<FPassage> Participants;
    for (const auto& Pair:Verified->Values)
    {
        const auto Stage=Pair.Value->AsObject();
        bool Completed=false,Here=false;
        if (!Stage || !Stage->TryGetBoolField(TEXT("completed"),Completed) ||
            !Stage->TryGetBoolField(TEXT("party_at_destination"),Here) || (Completed && !Here)) return false;
        if (!Here) continue;
        if (Participants.IsEmpty())
        {
            FItinerary Journey;
            if (!Load(Store,Order,Journey,Error) || Journey.Seats.IsEmpty()) return false;
            for (const auto& Seat:Journey.Seats)
                if (!Passage(Store,Order,Journey,Seat,false,At,Participants.AddDefaulted_GetRef(),Error)) return false;
        }
        TArray<FOGEntityId> Proofs; int64 Boundary=0;
        if (!Ids(Stage,TEXT("crossing_receipts"),Proofs,Error) || Proofs.Num()!=Participants.Num() ||
            !Tick(Stage,TEXT("world_tick_exact"),Boundary,Error)) return false;
        for (int32 Index=0;Index<Participants.Num();++Index)
        {
            const auto& Seat=Participants[Index];
            if (!Seat.bArrived || Seat.Receipt!=Proofs[Index] || Seat.Arrival>Boundary)
                return Fail(Error,TEXT("The party did not reach the mission site before this milestone."));
        }
    }
    return true;
}

bool FOGDispatchJourney::InvalidateReview(IOGWorldStore& Store,const FOGEntityId& Order,const FOGEntityId& Operation,
    int64 At,FString& Error)
{
    using namespace OGJourney;
    if (!Order.IsValid()) return true;
    bool Found=false; FOGDispatchRecord Header;
    if (!Store.TryReadDispatch(Order,Found,Header,Error) || !Found) return false;
    if (Header.Status!=EOGDispatchStatus::Active) return true;
    FName Kind; FString Original; int64 Revision=0; TSharedPtr<FJsonObject> Entity;
    if (!Store.TryReadEntity(Order,Found,Kind,Original,Revision,Error) || !Found ||
        Kind!=TEXT("dispatch") || !Parse(Original,Entity,Error)) return false;
    // One existing revision fence covers a changed physical handoff and a
    // changed milestone. A stale recall must not trigger a newly payable trip.
    Put(Entity,TEXT("last_passage_operation_id"),Operation);
    PutTick(Entity,TEXT("last_passage_update"),At);
    PutTick(Entity,TEXT("prior_passage_revision"),Revision);
    return Store.UpsertEntity(Order,Kind,Header.StartWorldTick,Json(Entity),Error);
}

bool FOGDispatchJourney::Withdraw(IOGWorldStore& Store,const FOGDispatchRecord& Order,const FOGEntityId& Cause,
    int64 At,FString& Error)
{
    using namespace OGJourney;
    FItinerary Journey;
    if (!Store.IsWriteTransactionActive() || !Load(Store,Order,Journey,Error)) return false;
    if (Journey.Seats.IsEmpty()) return true;
    if (Order.Status!=EOGDispatchStatus::Active || !Cause.IsValid() || At>=Order.ResolveWorldTick) return false;
    TArray<TSharedPtr<FJsonValue>> Outcomes;
    for (const auto& Seat:Journey.Seats)
    {
        FPassage Out,Home;
        if (!Passage(Store,Order,Journey,Seat,false,At,Out,Error) ||
            !Passage(Store,Order,Journey,Seat,true,At,Home,Error) || Home.Operation.IsValid() ||
            !Interrupt(Store,Order,Out,Cause,At,Error)) return false;
        auto Row=MakeShared<FJsonObject>(); Put(Row,TEXT("actor_id"),Out.Actor);
        Put(Row,TEXT("outward_operation_id"),Out.Operation);
        FString Reason;
        if (Home.bPresent) Reason=TEXT("Already at the holding.");
        else if (!Out.bArrived || !Out.bPresent) Reason=TEXT("The participant is no longer on the reviewed route.");
        else if (Out.bBlocked) Reason=TEXT("The destination body could not be placed safely.");
        else if (!Board(Store,Order,Seat,Cause,At,true,Reason,Error)) return false;
        if (Reason.IsEmpty()) Put(Row,TEXT("return_request_id"),Ticket(Order.DispatchId,Out.Actor,true));
        else Row->SetStringField(TEXT("reason"),Reason);
        Outcomes.Add(MakeShared<FJsonValueObject>(Row));
    }
    auto Result=MakeShared<FJsonObject>();
    Put(Result,TEXT("dispatch_id"),Order.DispatchId); Put(Result,TEXT("cause_event_id"),Cause);
    Result->SetArrayField(TEXT("passages"),MoveTemp(Outcomes));
    FOGWorldEvent Event;
    Event.EventId=StableId(Order.DispatchId.ToString()+TEXT(":withdrawal"));
    Event.WorldTick=At; Event.EventType=TEXT("dispatch.withdrawal_started"); Event.PrimaryEntity=Order.OwnerEntityId;
    Event.RelatedEntities=Order.ParticipantEntityIds; Event.RelatedEntities.AddUnique(Order.DispatchId);
    Event.RelatedEntities.AddUnique(Cause); Event.PayloadJson=Json(Result);
    return Store.AppendWorldEvent(Event,Error);
}

bool FOGDispatchJourney::Close(IOGWorldStore& Store,const FOGDispatchRecord& Order,int64 At,bool Recalled,
    FOGDispatchResolutionResult& Result,FString& Error)
{
    using namespace OGJourney;
    FItinerary Journey;
    if (!Store.IsWriteTransactionActive() || !Load(Store,Order,Journey,Error)) return false;
    if (Journey.Seats.IsEmpty()) return true;
    if (At<Order.ResolveWorldTick) return Fail(Error,TEXT("A journey cannot be closed before its original deadline."));
    const auto Withdrawal=StableId(Order.DispatchId.ToString()+TEXT(":withdrawal"));
    FOGWorldEvent Event; bool Found=false;
    if (!Store.TryReadWorldEvent(Withdrawal,Found,Event,Error)) return false;
    if (!Found || Event.EventType!=TEXT("dispatch.withdrawal_started") || Event.PrimaryEntity!=Order.OwnerEntityId ||
        Event.WorldTick<Order.StartWorldTick || Event.WorldTick>=Order.ResolveWorldTick ||
        !Event.RelatedEntities.Contains(Order.DispatchId))
        return Fail(Error,TEXT("A journey cannot settle without its withdrawal boundary."));
    TSharedPtr<FJsonObject> Payload;
    if (!Parse(Result.ResultJson,Payload,Error)) return false;
    TArray<TSharedPtr<FJsonValue>> Outcomes;
    int32 HomeCount=0;
    for (const auto& Seat:Journey.Seats)
    {
        FPassage Out,Home;
        if (!Passage(Store,Order,Journey,Seat,false,At,Out,Error) ||
            !Passage(Store,Order,Journey,Seat,true,At,Home,Error) || Out.bActive ||
            !Interrupt(Store,Order,Home,Withdrawal,At,Error)) return false;
        auto Row=MakeShared<FJsonObject>();
        Put(Row,TEXT("actor_id"),Out.Actor);
        if (Out.bArrived) Put(Row,TEXT("outward_receipt_id"),Out.Receipt);
        if (Home.bArrived) Put(Row,TEXT("return_receipt_id"),Home.Receipt);
        // Presence can be restored by another legitimate cause. Do not credit
        // the order with moving that person or fabricate a return ticket.
        const bool AtBase=Home.bPresent && !Home.bBlocked;
        Row->SetBoolField(TEXT("at_holding"),AtBase); Row->SetBoolField(TEXT("native_placement_recorded"),Home.bPlaced);
        if (AtBase) ++HomeCount;
        Outcomes.Add(MakeShared<FJsonValueObject>(Row));
    }
    const bool Everyone=HomeCount==Journey.Seats.Num();
    FString Summary;
    if (!Payload->TryGetStringField(TEXT("summary"),Summary)) return false;
    if (Recalled) Summary=TEXT("The order was withdrawn. Earlier results still stand.");
    else if (Summary==TEXT("The order returned under its authored risk policy."))
        Summary=TEXT("The party stopped work under its risk policy.");
    Summary+=Everyone?TEXT(" Everyone is back at the holding."):
        TEXT(" Not everyone is back at the holding. Remaining supplies stay with their carriers.");
    Payload->SetStringField(TEXT("summary"),Summary); Payload->SetBoolField(TEXT("party_at_holding"),Everyone);
    Payload->SetArrayField(TEXT("journey_outcomes"),MoveTemp(Outcomes)); Put(Payload,TEXT("withdrawal_receipt_id"),Withdrawal);
    Result.ResultJson=Json(Payload);
    return true;
}

bool FOGDispatchJourney::Review(IOGWorldStore& Store,const FOGDispatchRecord& Order,int64 At,
    FOGDispatchReview& Out,FString& Error)
{
    using namespace OGJourney;
    if (Order.Status!=EOGDispatchStatus::Active) return true; // History stays at settlement, not today's location.
    FItinerary Journey;
    if (!Load(Store,Order,Journey,Error)) return false;
    if (Journey.Seats.IsEmpty()) return true;
    bool Found=false; FOGWorldEvent Withdrawal;
    if (!Store.TryReadWorldEvent(StableId(Order.DispatchId.ToString()+TEXT(":withdrawal")),Found,Withdrawal,Error)) return false;
    if (Found)
    {
        if (Withdrawal.EventType!=TEXT("dispatch.withdrawal_started") || Withdrawal.PrimaryEntity!=Order.OwnerEntityId ||
            Withdrawal.WorldTick>At || !Withdrawal.RelatedEntities.Contains(Order.DispatchId)) return false;
        Out.bReturning=true;
        Out.Outcome=TEXT("Withdrawal in progress. Assignment ends at world tick ")+FText::AsNumber(Out.Deadline).ToString()+TEXT(".");
    }
    for (int32 Index=0;Index<Journey.Seats.Num();++Index)
    {
        FPassage Leg;
        if (!Passage(Store,Order,Journey,Journey.Seats[Index],Out.bReturning,At,Leg,Error)) return false;
        FString Description;
        if (Leg.bActive)
        {
            int64 Due=0;
            if (!Tick(Leg.State,TEXT("next_due_tick"),Due,Error)) return false;
            Description=Out.bReturning?TEXT("Homeward"):TEXT("Outward");
            Description+=Due<0?TEXT(" · awaiting passage."):TEXT(" · next crossing check at ")+FText::AsNumber(Due).ToString()+TEXT(".");
        }
        else if (Leg.bBlocked) Description=TEXT("Body placement blocked; the crossing has not been confirmed physically.");
        else if (Out.bReturning && Leg.bPresent) Description=TEXT("At the holding.");
        else if (Leg.bArrived && Leg.bPresent) Description=TEXT("At the destination.");
        else Description=Out.bReturning?TEXT("Not at the holding. No return passage in progress."):TEXT("Has not reached the destination.");
        Out.Milestones.Add(TEXT("Seat ")+FText::AsNumber(Index+1).ToString()+TEXT(" · ")+Description);
    }
    return true;
}
