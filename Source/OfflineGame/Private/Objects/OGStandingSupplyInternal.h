#pragma once

#include "Objects/OGStandingSupplyProfile.h"

class UOGTransportDefinition;

namespace OGStandingSupply
{
struct FTerms
{
    const UOGStandingSupplyProfile* Outlet=nullptr;
    const UOGTransportDefinition* Transport=nullptr;
    const FOGMerchantRestockRule* Rule=nullptr;
    const FOGObjectOfferSpecification* ProviderOffer=nullptr;
    const FOGObjectOfferSpecification* MerchantOffer=nullptr;
    FString Fingerprint;
    int64 Opens=0,Closes=-1;
    bool Bind(const UOGStandingSupplyProfile& Source,const FOGStandingSupplyAgreement& Agreement,
        const FOGDefinitionResolver& Resolve,FString& Error);
};
}

/** Stack-scoped only; only the clock-bound agreement join supplies this to
 * the existing restock path. A read-only assessment never calls StartShipment. */
struct FOGStandingSupplyTurn
{
    explicit FOGStandingSupplyTurn(const FOGStandingSupplyAgreement& In):Agreement(In) {}
    const FOGStandingSupplyAgreement& Agreement;
    FOGEntityId Program;
    FOGEntityId SupplierPublication;
    FOGEntityId MerchantPublication;
    bool bAssess=false;
    bool bProposed=false;
    int64 LastDispatch=-1;
    FOGEntityId Shipment;
    FOGEntityId Delivery;
    int32 Released=0;
};
