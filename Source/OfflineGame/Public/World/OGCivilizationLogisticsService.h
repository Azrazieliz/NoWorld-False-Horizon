#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGStrategyExpansionRecords.h"
#include "World/OGTransportDefinition.h"

class UOGCivilizationDevelopmentDefinition;
class FOGCanonicalClockRuntime;
class FOGOptionalPackageHost;
class FJsonObject;
struct FOGLogisticsResumeReview;
struct FOGStrategicRuleContext;

using FOGLogisticsCapabilityValidator =
    TFunction<bool(
        const FOGEntityId& OwnerEntityId,
        const FOGContentId& TransportCapabilityId,
        const FOGEntityId& OriginLocationId,
        const FOGEntityId& OriginRealityId,
        const FOGEntityId& DestinationLocationId,
        const FOGEntityId& DestinationRealityId,
        FString& OutError)>;

/**
 * Data-driven civilization development and capability-grounded logistics.
 *
 * No universal modernization/era level exists. Route viability is validated
 * against the actual owned transport capability, including teleportation or
 * dimensional movement when content says it is valid.
 */
class OFFLINEGAME_API FOGCivilizationLogisticsService
{
public:
    explicit FOGCivilizationLogisticsService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool SetCivilizationState(
        const FOGCivilizationStateRecord& State,
        FString& OutError);

    bool SetCivilizationDimension(
        const FOGCivilizationDimensionRecord& Dimension,
        FString& OutError);

    bool SaveLogisticsRoute(
        const FOGLogisticsRouteRecord& Route,
        int64 WorldTick,
        const FOGLogisticsCapabilityValidator& CapabilityValidator,
        FString& OutError);

    bool BeginCivilizationDevelopment(const FOGEntityId& Civilization,const FOGEntityId& Territory,
        const FOGContentId& Definition,int64 Tick,FString& Error,
        const TMap<FName,FOGEntityId>& SettlementRoles={});
    static bool ReadSettlementMembership(IOGWorldStore&,const FOGEntityId&,const FOGTerritoryRecord&,
        int64 Tick,bool& Member,FString& Error);
    static bool DecodeSettlementRoles(const TSharedPtr<FJsonObject>& Payload,const FOGStrategicRuleContext* Context,
        TMap<FName,FOGEntityId>& Out,FString& Error);
    bool AdvanceCivilizations(int64 WorldTick,FString& Error);
    bool AdvanceCivilization(const FOGEntityId& Civilization,int64 WorldTick,int64& OutNextDue,
        FString& Error,FOGCanonicalClockRuntime* Clock=nullptr);
    bool SetCivilizationManager(const FOGEntityId& Civilization,const FOGEntityId& Territory,
        const FOGEntityId& Superior,const FOGEntityId& Manager,const FOGEntityId& Request,int64 Tick,FString& Error);

    bool StartShipment(const FOGShipmentRequest& Request,int64 WorldTick,
        FOGEntityId& OutShipmentId,int64& OutDueWorldTick,FString& OutError);
    bool SaveAuthoredLogisticsRoute(const FOGLogisticsRouteRecord& Route,const FOGEntityId& Provider,
        int64 WorldTick,FString& OutError);
    bool AdvanceShipment(const FOGEntityId& ShipmentId,int64 WorldTick,bool bOffline,
        int64& OutNextDueWorldTick,FString& OutOutcomeJson,FString& OutError);
    /** Reconsider only existing endpoint waits. No arrival or custody
     * mutation is authorized by the restoration receipt itself. */
    bool ObserveRestoredEndpoint(const FOGEntityId& Site,const FOGEntityId& Receipt,int64 WorldTick,FString& OutError);
    bool RefreshShipmentDeadline(const FOGEntityId& ShipmentId,int64 WorldTick,FString& OutError);
    bool DescribeShipmentConsequences(const FOGEntityId& ShipmentId,int64 WorldTick,bool bOffline,
        TSharedPtr<FJsonObject>& Out,FString& OutError);
    bool RerouteShipment(const FOGEntityId& ShipmentId,const FOGEntityId& Owner,
        const TArray<FOGEntityId>& Routes,const FOGEntityId& DestinationOwner,int64 WorldTick,
        int64& OutNextDueWorldTick,FString& OutError);
    /** Finds the shortest viable authored-duration path through the owner's actual routes. */
    bool FindTransportPath(const FOGEntityId& Owner,const FOGEntityId& Provider,
        const FOGEntityId& Origin,const FOGEntityId& Destination,int64 WorldTick,
        TArray<FOGEntityId>& OutRouteIds,FString& OutError);

private:
    friend class FOGObjectActionService;
    /** A stock proposal, not a reservation. The departure still has to
     * re-prove the real route, provider, custody and charges at EnterLeg. */
    bool MerchantShipmentLimit(const FOGLogisticsRouteRecord& Route,const FOGTransportPlan& Plan,
        const FOGEntityId& Provider,const FOGLargeNumber& UnitLoad,int32 Requested,int64 At,
        int32& Units,FString& Error);
    friend class FOGWorldStrategicRuntime;
    /** Stage a due action within its owning command; never resolve cargo in a button handler. */
    bool ResumeShipment(const FOGEntityId& ShipmentId,const FOGEntityId& Owner,const FOGEntityId& ReceiptId,
        const FString& Witness,int64 WorldTick,FOGOptionalPackageHost* Host,FOGLogisticsResumeReview& Current,
        int64& OutNextDueWorldTick,FString& OutError);
    IOGWorldStore& Store;
};
