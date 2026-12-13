#pragma once

#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "World/OGMilitaryExecutionDefinition.h"
#include "OGTransportDefinition.generated.h"

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGTransportResourceLoad
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ResourceId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber LoadPerUnit;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGTransportObjectLoad
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ObjectId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber LoadPerUnit;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGTransportOutcomeRule
{
    GENERATED_BODY()
    /** delivered / interrupted / lost / returned / delayed / captured. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Outcome;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryCapabilityComparison> InterceptionComparisons;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 CargoLossBps = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MilitaryLossBps = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGMilitaryCapabilityChange> MilitaryCapabilityChanges;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DelayTicks = 0;
    /** Named context binding; capture transfers to its actual resource balance. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName CaptureOwnerBinding;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGTransportPlan
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson;
    /** Optional remote interdiction predicate. Without it only actual endpoint presence is considered. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString InterceptorRequirementsJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DurationTicks = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bLocalDuration = false;
    /** Zero keeps a journey at its real waypoint until an explicit resume/reroute
     * or an expressly admitted capacity-release dependency. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 AvailabilityRetryTicks = 0;
    /** A provider may autonomously reconsider a capacity-blocked departure
     * when another actual journey releases this route or carrying pool. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bWakeOnCapacityRelease = false;
    /** Shared physical pool; all journeys by one provider reserve this pool across routes. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId CapacityPoolId;
    /** Installed carrying capacity, gated by the actual provider requirements. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber FixedCapacity;
    /** When specified, capacity is read from the provider Army's actual vector instead. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ProviderCapacityCapability;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 KnownRiskBps = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGTransportResourceLoad> ResourceLoads;
    /** Physical goods retain their real item identity and history in shipment custody. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGTransportObjectLoad> ObjectLoads;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber MilitaryUnitLoad;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> DepartureCosts;
    /** Cross-Reality travel may have a Junction dependency, or an authored independent mechanism. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequiresOpenJunction = false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RequestedIrreversibleLossBps = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOfflineNewLossBps = 0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bProtectedCollapse = false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGTransportOutcomeRule> Outcomes;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGTransportDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGTransportDefinition();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGTransportPlan Plan;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

struct OFFLINEGAME_API FOGShipmentPhysicalCargo
{
    FOGEntityId ItemId;
    int32 Units=1;
};

struct OFFLINEGAME_API FOGShipmentRequest
{
    FOGEntityId OwnerId, DestinationOwnerId, ProviderId;
    /** Optional controlled Territory/Core stockpile. Invalid uses the issuer's balance. */
    FOGEntityId SourceOwnerId;
    TArray<FOGEntityId> RouteIds;
    TArray<FOGProjectResourceCost> Cargo;
    TArray<FOGShipmentPhysicalCargo> PhysicalCargo;
    /** Optional whole-army deployment. Reinforcement transfers a whole independently constituted detachment. */
    FOGEntityId MovingArmyId, ReinforceArmyId;
};
