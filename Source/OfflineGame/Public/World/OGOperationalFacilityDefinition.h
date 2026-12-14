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

/** An authored aggregate occupation, not a named Character assignment.
 * The resident requirement includes the worker. Occupied residents cannot
 * simultaneously staff a second installation in the same settlement. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSettlementProfession
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ProfessionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 Workers=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ResidentsPerWorker=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> RequiredMetNeeds;
    /** Receives the actual civilization, dimensions, settlement and facility.
     * Identity, technology or qualifications are never inferred from a title. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString QualifiedWhen;
};

/** Commissioned through a settlement Project. RequiredOperationalFacilities
 * identify slots of this charter, not fixed UUIDs from a different World.
 * Housing is standing accommodation while the physical site is usable.
 * Recurring output additionally requires a continuously assigned crew.
 * ResourceOwner may explicitly name the enrolled 'territory' account. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGSettlementFacilityDefinition : public UOGOperationalFacilityDefinition
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 HousingPlaces=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 StaffingPriority=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSettlementProfession> RequiredProfessions;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};
