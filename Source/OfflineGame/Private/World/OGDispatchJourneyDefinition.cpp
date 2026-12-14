#include "World/OGDispatchJourneyDefinition.h"

#include "OGDispatchJourney.h"
#include "OGMilitaryLogisticsInternal.h"
#include "OGWorldLandmark.h"
#include "World/OGWorldExplorationService.h"
#include "World/OGWorldSurface.h"

namespace
{
bool JourneyDefinitionError(FString& Error,const TCHAR* Message) { Error=Message; return false; }

bool JourneyParticipant(FName Name)
{
    // The parent mission validation resolves the actual slot and party minimum.
    return Name.ToString().StartsWith(TEXT("participant_"),ESearchCase::IgnoreCase);
}

bool QuoteJourneyCosts(const TArray<FOGProjectResourceCost>& Costs,const FOGEntityId& Actor,
    bool Supply,bool Returning,FOGGatheringDispatchQuote& Quote,TMap<FOGContentId,int64>& Total,
    TArray<TSharedPtr<FJsonValue>>& Terms,FString& Error)
{
    for (const auto& Cost:Costs)
    {
        if (Cost.Amount==0) continue;
        int64& Required=Total.FindOrAdd(Cost.ResourceId);
        if (Cost.Amount<0 || Required>MAX_int64-Cost.Amount)
            return JourneyDefinitionError(Error,TEXT("The party's actual travel costs cannot be added exactly."));
        Required+=Cost.Amount;
        auto& Fare=Quote.JourneyTerms.AddDefaulted_GetRef();
        Fare.Participant=Actor; Fare.Resource=Cost.ResourceId; Fare.Amount=Cost.Amount;
        Fare.bSupply=Supply; Fare.bHomeward=Returning;
        auto Term=MakeShared<FJsonObject>(); Term->SetStringField(TEXT("resource"),Cost.ResourceId.ToString());
        OGMilitaryLogistics::PutTick(Term,TEXT("amount"),Cost.Amount);
        Terms.Add(MakeShared<FJsonValueObject>(Term));
    }
    return true;
}
}

bool UOGDispatchJourneyDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (DispatchType==EOGDispatchType::Gathering || bTransferHoldingStock || LocationId==TargetLocationId ||
        MissionStages.IsEmpty() || Seats.Num()!=MaximumPartySize)
        return JourneyDefinitionError(Error,TEXT("A journey needs distinct sites, real mission work and a travel plan per seat. Load supplies instead of a distant stock transfer."));
    for (const auto& Seat:Seats)
    {
        if (!Seat.Outward.IsValid() || !Seat.Homeward.IsValid() || Seat.Outward==Seat.Homeward)
            return JourneyDefinitionError(Error,TEXT("Each participant needs the actual outward and homeward crossings."));
        TSet<FOGContentId> Loaded;
        for (const auto& Supply:Seat.Supplies)
        {
            if (!Supply.ResourceId.IsValid() || Supply.Amount<=0 || Loaded.Contains(Supply.ResourceId))
                return JourneyDefinitionError(Error,TEXT("Departure supplies must name distinct stock and positive amounts."));
            Loaded.Add(Supply.ResourceId);
        }
    }
    for (const auto& Objective:Objectives)
        if (Objective.bMandatory && (!Objective.CompletionStageId.IsValid() ||
            !MissionStages.ContainsByPredicate([&](const auto& Stage)
                { return Stage.StageId==Objective.CompletionStageId && Stage.ObjectiveId==Objective.ObjectiveId; })))
            return JourneyDefinitionError(Error,TEXT("The party must accomplish mandatory work at its destination, not merely outlast the deadline."));
    for (const auto& Stage:MissionStages)
        for (const auto& Move:Stage.ResourceTransfers)
            if (!JourneyParticipant(Move.SourceBinding) ||
                (!JourneyParticipant(Move.DestinationBinding) && Move.DestinationBinding!=TEXT("target") && Move.DestinationBinding!=TEXT("location")))
                return JourneyDefinitionError(Error,TEXT("A journey can hand over only a present participant's supplies to another member or the destination."));
    return true;
}

bool FOGDispatchJourney::Quote(IOGWorldStore& Store,const UOGDispatchJourneyDefinition& D,
    FOGGatheringDispatchQuote& Out,int64 At,const TSharedPtr<FJsonObject>& Plan,FString& Error)
{
    using namespace OGMilitaryLogistics;
    Out.bHasJourney=true;
    if (Out.ParticipantIds.Num()<Out.MinimumPartySize || Out.ParticipantIds.Num()>D.Seats.Num())
        return true; // The party picker has not filled the required seats yet.
    auto* Library=UOGDefinitionLibrary::Get();
    if (!Library) return JourneyDefinitionError(Error,TEXT("The installed traversal catalogue is unavailable."));
    int64 First=D.DurationTicks,Last=0;
    for (const auto& Stage:D.MissionStages)
    {
        First=FMath::Min(First,Stage.OffsetWorldTicks);
        Last=FMath::Max(Last,Stage.OffsetWorldTicks);
    }
    FOGWorldSiteGround Origin,Target;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,D.LocationId,At,Origin,Error) ||
        !FOGWorldSurfaceService::ReadSupportAt(Store,D.TargetLocationId,At,Target,Error)) return false;
    if (!Origin.CanRealize() || !Target.CanRealize())
    { Out.Reason=TEXT("The journey has lost a usable departure or arrival surface."); return true; }
    TMap<FOGContentId,int64> Load,Fares;
    TArray<TSharedPtr<FJsonValue>> Members;
    for (int32 Index=0;Index<Out.ParticipantIds.Num();++Index)
    {
        const auto& Actor=Out.ParticipantIds[Index];
        const auto& Seat=D.Seats[Index];
        FOGWorldPresenceRecord Presence; bool Found=false;
        if (!Store.TryReadWorldPresence(Actor,Found,Presence,Error)) return false;
        if (!Found || Presence.EntityId!=Actor || Presence.LocationId!=D.LocationId || Presence.UpdatedWorldTick<0 ||
            Presence.UpdatedWorldTick>At || Actor==D.LocationId || Actor==D.TargetLocationId || Actor==Out.RulerId)
        { Out.Reason=TEXT("Everyone must be present at the issuing holding to set out."); return true; }
        auto Row=MakeShared<FJsonObject>(); Put(Row,TEXT("actor_id"),Actor);
        TArray<TSharedPtr<FJsonValue>> Cargo;
        if (!QuoteJourneyCosts(Seat.Supplies,Actor,true,false,Out,Load,Cargo,Error)) return false;
        for (const auto& Stock:Seat.Supplies)
        {
            int64 Held=0;
            if (!Store.TryReadResourceBalance(Actor,Stock.ResourceId,Found,Held,Error,At)) return false;
            if (Held<0 || Held>MAX_int64-Stock.Amount)
            { Out.Reason=TEXT("A party member cannot carry all of the assigned supplies."); return true; }
        }
        Row->SetArrayField(TEXT("supplies"),MoveTemp(Cargo));
        for (const bool Back:{false,true})
        {
            const auto& Definition=Back?Seat.Homeward:Seat.Outward;
            const auto* Action=Cast<UOGWorldExplorationDefinition>(Library->Resolve(UOGWorldExplorationDefinition::SystemId(),Definition));
            if (!Action)
            { Out.Reason=TEXT("The installed journey is missing one of its crossings."); return true; }
            if (!Action->ValidateDefinition(Error)) return false;
            if (Action->DefinitionId!=Definition || Action->ActionKind!=TEXT("traverse") ||
                Action->IsA<UOGWorldLandmarkDefinition>() || Action->bRequiresContinuousNativeContact ||
                !Action->bReserveActor || !Action->bRequiresUnassignedActor ||
                Action->OriginLocationId!=(Back?D.TargetLocationId:D.LocationId) ||
                Action->DestinationLocationId!=(Back?D.LocationId:D.TargetLocationId) ||
                (Action->TargetEntityId.IsValid() && Action->TargetEntityId!=Action->DestinationLocationId) ||
                !Action->Outcomes.ContainsByPredicate([](const auto& O){return O.State==TEXT("completed") && O.bMoveToDestination;}) ||
                Action->Outcomes.ContainsByPredicate([](const auto& O){return O.bMoveToDestination && O.State!=TEXT("completed");}))
                return JourneyDefinitionError(Error,TEXT("The selected exploration action does not provide the reviewed endpoint-to-endpoint passage."));
            int64 Due=0;
            if (!Deadline(Store,Action->OriginLocationId,Back?At+Last:At,Action->DurationTicks,Action->bLocalDuration,Due,Error)) return false;
            if (Due>=(Back?At+D.DurationTicks:At+First))
            { Out.Reason=TEXT("The crossing would not finish before the next required mission boundary."); return true; }
            FString Fingerprint;
            if (!OGWorldLandmark::Fingerprint(*Action,Fingerprint,Error)) return false;
            auto Leg=MakeShared<FJsonObject>();
            Leg->SetStringField(TEXT("definition_id"),Definition.ToString());
            Leg->SetStringField(TEXT("fingerprint"),Fingerprint);
            Leg->SetBoolField(TEXT("arrival_witness"),Action->bRequiresNativeWitness);
            Out.bNeedsArrivalWitness|=Action->bRequiresNativeWitness;
            TArray<TSharedPtr<FJsonValue>> Costs;
            if (!QuoteJourneyCosts(Action->Costs,Actor,false,Back,Out,Fares,Costs,Error)) return false;
            Leg->SetArrayField(TEXT("costs"),MoveTemp(Costs));
            Row->SetObjectField(Back?TEXT("homeward"):TEXT("outward"),Leg);
        }
        Members.Add(MakeShared<FJsonValueObject>(Row));
    }
    for (const bool Supplies:{true,false})
    {
        const auto& Required=Supplies?Load:Fares;
        for (const auto& Cost:Required)
        {
            bool Found=false; int64 Available=0;
            if (!Store.TryReadResourceBalance(Supplies?D.LocationId:Out.RulerId,Cost.Key,Found,Available,Error,At)) return false;
            if (!Found || Available<Cost.Value)
            {
                Out.Reason=Supplies?TEXT("The issuing holding lacks the party's actual supplies."):
                    TEXT("Your reserves cannot cover the outward and return fares.");
                return true;
            }
        }
    }
    Plan->SetArrayField(TEXT("journey_v1"),MoveTemp(Members));
    return true;
}
