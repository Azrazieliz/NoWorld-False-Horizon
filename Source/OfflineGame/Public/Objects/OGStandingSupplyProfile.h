#pragma once

#include "Objects/OGObjectOfferDefinition.h"
#include "OGStandingSupplyProfile.generated.h"

/** Supplier-authored release of its own saleable stock to a specific outlet.
 * The matching outlet rule sets the receiving limit, item and transport terms.
 * This is a consignment, not permission to charge a customer or invent a sale. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGStandingSupplyAgreement
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId AgreementId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SupplierOfferActionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGEntityId MerchantId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId MerchantProfileId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RestockId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId TransportDefinitionId;
    /** When no shipment can leave, the provider's own cadence for looking again. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ReviewIntervalWorldTicks=0;
    /** Do not release this many of the supplier's own saleable units. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 RetainedSupplierUnits=0;
};

/** Both parties opt in separately. The outlet marks rules fulfilled by a
 * provider instead of the browse action. The supplier publishes the agreement
 * from its own bound profile. Other offers and legacy restocks are unchanged. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGStandingSupplyProfile : public UOGObjectOfferDefinition
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> ProviderManagedRestocks;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGStandingSupplyAgreement> Consignments;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
