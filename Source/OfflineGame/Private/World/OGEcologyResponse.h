#pragma once

#include "World/OGEcologyCycle.h"

/** Source-defined, site-local demography inside the ordinary occupied
 * ecology interval. Neither a grant of physical access nor a new clock.
 * The only durable active state on a source is its activation receipt. */
struct FOGEcologyResponse
{
    using FHabitat=OGEcologyCycle::FHabitat;
    int64 Capacity=0,Supply=0,Maintenance=0;
    bool Recruit=false,ExcessOnly=false;
    FOGContentId Stage;
    FOGEntityId Receipt;

    static bool Enroll(IOGWorldStore& Store,const FOGEcologySourceState& S,const FOGEcologyPopulation& P,
        const FHabitat& H,const FOGEntityId& Cause,const TSharedPtr<FJsonObject>& Cycle,
        int64 At,FOGOptionalPackageHost* Host,FString& Error);
    static bool Read(IOGWorldStore& Store,const FOGEcologySourceState& S,const FOGEcologyPopulation& P,
        const FHabitat& H,int64 At,FOGOptionalPackageHost* Host,FOGEcologyResponse& Out,FString& Error);

    /** Called after feeding and real departures, before recruitment.
     * Only settled adults and uncommitted reserve can establish a stage. */
    bool Close(IOGWorldStore& Store,const FOGEcologySourceState& S,const FOGEcologyPopulation& P,
        const FHabitat& H,const FOGEntityId& Cause,const TSharedPtr<FJsonObject>& Cycle,
        int64 Start,int64 At,int64 Residents,int64 Fed,int64& Energy,FOGOptionalPackageHost* Host,FString& Error);
    bool Commit(IOGWorldStore& Store,FOGEcologySourceState& S,int64 Members,int64 Energy,int64 At,
        bool& Changed,FString& Error);
    void Describe(const TSharedPtr<FJsonObject>& Payload,FOGWorldEvent& Event) const;
private:
    FOGEntityId Prior,Next;
    TSharedPtr<FJsonObject> Activation,Tests;
};
