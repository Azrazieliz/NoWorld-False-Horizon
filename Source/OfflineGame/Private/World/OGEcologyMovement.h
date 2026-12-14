#pragma once

#include "World/OGEcologyCycle.h"

/** Regional movement is not a fabricated chain of physical contacts.
 * Members remain exposed to ordinary depletion and maintenance at source
 * until an actual admitted corridor has stayed open long enough to cross.
 * The existing ecology phase owns the route and the two-site transaction. */
namespace OGEcologyMovement
{
    struct FArrival
    {
        int64 Count=0,Energy=0;
        FOGEcologySourceState Destination;
        TSharedPtr<FJsonObject> Evidence;
        FOGEntityId Receipt;
    };

    bool Enroll(IOGWorldStore& Store,const FOGEcologySourceState& Source,const FOGEcologyPopulation& Terms,
        const OGEcologyCycle::FHabitat& Habitat,const FOGEntityId& Cause,const TSharedPtr<FJsonObject>& Cycle,
        int64 At,FOGOptionalPackageHost* Host,FString& Error);
    bool Advance(IOGWorldStore& Store,const FOGEcologySourceState& Source,const FOGEcologyPopulation& Terms,
        const OGEcologyCycle::FHabitat& Habitat,const FOGEntityId& Cause,const TSharedPtr<FJsonObject>& Cycle,
        int64 Fed,int64 Energy,int64 At,FArrival& Arrival,FOGOptionalPackageHost* Host,FString& Error);
    bool Publish(IOGWorldStore& Store,const FOGEcologySourceState& Source,const FOGEntityId& Runtime,
        const FOGEntityId& Cause,int64 Before,int64 PriorReserve,int64 PriorRevision,int64 At,
        FArrival& Arrival,FString& Error);
    bool Newcomers(const TSharedPtr<FJsonObject>& Cycle,const FOGEcologySourceState& Source,
        int64& Count,int64& Energy,FString& Error);
}
