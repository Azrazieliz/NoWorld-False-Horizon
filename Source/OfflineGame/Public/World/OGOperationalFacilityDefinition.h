#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "World/OGTerritoryStateRecords.h"
#include "OGOperationalFacilityDefinition.generated.h"

/** A facility type's actual operation. Instance identity and receipt history
 * remain in the existing Project-created production_facility entity. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGOperationalFacilityDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGOperationalFacilityDefinition() { System = DefinitionSystem(); }
    static FName DefinitionSystem() { return TEXT("operational_facility"); }
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGLargeNumber MaximumDurability;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGLargeNumber MinimumOperationalDurability;
    /** Zero means no recurring production process; physical functionality remains. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 OperationIntervalWorldTicks = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString OperationAllowedWhen;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bRequiresSecuredControl = false;
    /** controller / facility / location; no implicit global stock transfer. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName ResourceOwner = FName(TEXT("controller"));
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGEntityId> RequiredOperationalFacilities;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGProjectResourceCost> Consumes;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGProjectResourceCost> Produces;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};
