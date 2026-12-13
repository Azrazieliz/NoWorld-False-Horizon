#pragma once

#include "CoreMinimal.h"
#include "World/OGDomainConceptSynthesis.h"
#include "World/OGDomainManagement.h"

/** Player intent review backed by the actual constructor and operation cost
 * projection. Qualification is not acquisition or a grant to skip settlement. */
struct OFFLINEGAME_API FOGDomainConstructionReview
{
    FOGDomainConceptConstruction Construction;
    FOGDomainOperationReview Costs;
    FString Witness;
    bool bMayRequest=false;
};

class OFFLINEGAME_API FOGDomainConstructionManagement
{
public:
    static bool Review(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGDomainConceptConstructionRequest& Request,int64 Tick,
        FOGDomainConstructionReview& Out,FString& Error);
    /** Read the original paid operation receipt without requiring its sources
     * still to be installed. An unresolved UI submission keeps its request ID. */
    static bool ReadApplied(IOGWorldStore& Store,const FOGDomainConceptConstructionRequest& Request,
        int64 Tick,bool& Applied,FOGContentId& Result,FString& Error);
};
