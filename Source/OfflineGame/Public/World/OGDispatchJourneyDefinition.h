#pragma once

#include "World/OGGatheringDispatch.h"
#include "World/OGTerritoryStateRecords.h"
#include "OGDispatchJourneyDefinition.generated.h"

/** Ordered as the party in the reviewed order. Each ID references an
 * installed world.exploration_action traversal, not a movement shortcut. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDispatchJourneySeat
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId Outward;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId Homeward;
    /** Actual stock moved into this actor's resource custody on departure.
     * It is not an advance grant, a second balance or an automatic refund. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> Supplies;
};

/** A round trip is an opt-in specialization of the ordinary Dispatch.
 * The outbound and return traversal of each participant share the existing
 * exploration clock, outcome and physical destination handoff. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGDispatchJourneyDefinition : public UOGGatheringDispatchDefinition
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDispatchJourneySeat> Seats;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};
