#pragma once

#include "CoreMinimal.h"
#include "World/OGTransportDefinition.h"
#include "World/OGStrategyExpansionRecords.h"

class IOGWorldStore;
class FOGOptionalPackageHost;

struct OFFLINEGAME_API FOGLogisticsResourceReview
{
    FOGContentId Id;
    int64 Amount=0;
    int64 Balance=0;
    /** For departure charges paid from the same wallet as the cargo. */
    int64 AvailableAfterCargo=0;
};
struct OFFLINEGAME_API FOGLogisticsLegReview
{
    FOGEntityId RouteId,OriginLocationId,DestinationLocationId;
    FOGContentId MechanismId;
    FName Status;
    FOGLargeNumber Load,RouteCapacity,ProviderCapacity;
    int64 AuthoredDuration=0;
    bool bLocalDuration=false;
    int32 KnownRiskBps=0;
    bool bCurrentlyConnected=false;
    TArray<FOGProjectResourceCost> DepartureCosts;
};
struct OFFLINEGAME_API FOGLogisticsItemReview
{
    FOGEntityId ItemId;
    FOGContentId DefinitionId;
    int64 Available=0;
    int32 Units=0;
};
struct OFFLINEGAME_API FOGLogisticsDepartureReview
{
    FOGEntityId OwnerId,ProviderId,SourceOwnerId,DestinationOwnerId;
    FOGEntityId OriginLocationId,DestinationLocationId;
    TArray<FOGLogisticsResourceReview> Cargo,DepartureCosts;
    TArray<FOGLogisticsItemReview> Items;
    FOGEntityId MovingArmyId,ReinforceArmyId;
    int64 Headcount=0;
    TArray<FOGLogisticsLegReview> Legs;
    bool bMayRequest=false;
    FName BlockedReason;
    FString Witness;
};
struct OFFLINEGAME_API FOGLogisticsShipmentView
{
    FOGEntityId ShipmentId,OwnerId,ProviderId,SourceOwnerId,DestinationOwnerId;
    FOGEntityId OriginLocationId,DestinationLocationId,CurrentLocationId;
    FName Status;
    int64 CreatedWorldTick=0,UpdatedWorldTick=0;
    /** A zero-duration unscheduled wait, never an interruption or a running leg. */
    bool bManualWait=false;
    TArray<FOGProjectResourceCost> Cargo;
    TArray<FOGEntityId> RouteIds;
};
struct OFFLINEGAME_API FOGLogisticsResumeReview
{
    FOGEntityId ShipmentId,ProviderId,MovingArmyId,ReinforceArmyId;
    int64 Headcount=0;
    bool bInTransit=false;
    bool bCanAsk=false;
    FName BlockedReason;
    int32 KnownRiskBps=0;
    TArray<FOGProjectResourceCost> HeldCargo;
    TArray<FOGLogisticsItemReview> HeldItems;
    /** Unpaid leg only. An already-travelled leg is never charged a second time. */
    TArray<FOGLogisticsResourceReview> PossibleDepartureCosts;
    FString Witness;
};
struct OFFLINEGAME_API FOGLogisticsRouteReview
{
    FOGLogisticsRouteRecord Route;
    FOGEntityId ProviderId;
    int64 Duration=0;
    bool bLocalDuration=false;
    TArray<FOGProjectResourceCost> Costs;
    FString Witness;
};
struct OFFLINEGAME_API FOGLogisticsManagement
{
    static bool ReviewNewRoute(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& Owner,
        const FOGEntityId& Provider,const FOGEntityId& RequestId,const FOGEntityId& Origin,const FOGEntityId& Destination,
        const FOGContentId& Mechanism,int64 Tick,FOGLogisticsRouteReview& Out,FString& Error);
    /** No escrow, reservations, source consumption or time advancement occurs.
     * The new shipment's subject-dependent eligibility is settled on departure
     * by the original StartShipment transaction, never by a fabricated subject. */
    static bool ReviewShipment(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGShipmentRequest& Request,int64 Tick,FOGLogisticsDepartureReview& Out,FString& Error);
    static bool ReviewResourceShipment(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGShipmentRequest& Request,int64 Tick,FOGLogisticsDepartureReview& Out,FString& Error);
    static bool ReadOwnedShipment(IOGWorldStore& Store,const FOGEntityId& Owner,
        const FOGEntityId& Shipment,int64 Tick,FOGLogisticsShipmentView& Out,FString& Error);
    static bool ReviewResume(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& Owner,
        const FOGEntityId& Shipment,int64 Tick,FOGLogisticsResumeReview& Out,FString& Error);
};
