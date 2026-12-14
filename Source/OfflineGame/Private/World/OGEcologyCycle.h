#pragma once

#include "World/OGEcologySourceState.h"
#include "World/OGEcologyPopulation.h"
#include "World/OGWorldSurface.h"
#include "OGWorldCatchment.h"

class FOGOptionalPackageHost;
struct FOGWorldEvent;

/** Occupied phase of the existing ecology_recovery lifecycle. Dormant
 * stock, recovery and demography never own separate competing timers. */
namespace OGEcologyCycle
{
    struct FHabitat
    {
        FOGWorldSiteGround Ground;
        FOGSiteEnvironment Environment;
        FOGEntityId Reality,Parent,Territory;
        bool Accessible=false;
        bool Suitable() const { return Ground.CanRealize() && Environment.Suitable; }
    };

    bool HabitatAt(IOGWorldStore& Store,const FOGEcologySourceState& Source,int64 At,FHabitat& Out,FString& Error);
    bool ReadTerms(IOGWorldStore& Store,const FOGEcologySourceState& Source,int64 At,
        FOGEcologyPopulation& Profile,UOGEcologyHarvestDefinition*& Rule,FString& Error);
    bool Observe(IOGWorldStore& Store,const FOGEntityId& Runtime,const FOGEcologySourceState& Source,
        const FOGWorldEvent& Receipt,int64 At,FOGOptionalPackageHost* Host,FString& Error);
    bool Advance(IOGWorldStore& Store,const FOGEntityId& Runtime,const TSharedPtr<FJsonObject>& State,
        int64 Created,int64 At,int64& OutDue,FString& Outcome,FOGOptionalPackageHost* Host,FString& Error);
}
