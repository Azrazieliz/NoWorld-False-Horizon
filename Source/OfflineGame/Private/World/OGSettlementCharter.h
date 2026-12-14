#pragma once

#include "World/OGWorldConstruction.h"

struct FOGWorldEvent;

/** The receipt, not a role name or a Location alone, opens an instance
 * namespace. A different world's instance can reuse the same authored slots. */
struct FOGSettlementEnrollment
{
    FOGEntityId Charter,Site,Civilization,Territory;
    FOGContentId Program;
    FName Role;
    FOGEntityId Facility(const FOGEntityId& Slot) const;
};

/** Generation can expose an addressable physical site, never a settlement
 * population, spatial entitlement or sovereign claim. Only a separate
 * admitted civilization development effect can exercise its charter. */
namespace OGSettlementCharter
{
    bool Validate(const FOGWorldConstructionArchetype& Archetype,const TSharedPtr<FJsonObject>& Properties,
        const FOGDefinitionResolver* Resolve,FString& Error);
    bool Publish(IOGWorldStore& Store,const FOGWorldConstructionRequest& Request,const FOGEntityId& Receipt,
        const FOGConstructedWorldNode& Node,const TSharedPtr<FJsonObject>& Properties,
        TMap<FString,int32>& Ordinals,int64 At,FString& Error);
    bool ValidateSelectors(const TSharedPtr<FJsonObject>& Payload,FString& Error);
    bool ValidateGeography(IOGWorldStore& Store,const FOGWorldEvent& Authority,const TSharedPtr<FJsonObject>& Payload,
        const TSharedPtr<FJsonObject>& Outcome,const FOGEntityId& Territory,int64 Tick,FString& Error);
    bool Enroll(IOGWorldStore& Store,const FOGStrategicRuleContext& Context,const FOGEntityId& Cause,
        const TSharedPtr<FJsonObject>& Payload,const FOGEntityId& Civilization,const FOGEntityId& Territory,
        const FOGContentId& Program,TMap<FName,FOGEntityId>& Roles,FString& Error);
    bool Inspect(IOGWorldStore& Store,const FOGEntityId& Site,const FOGEntityId& Civilization,
        const FOGEntityId& Territory,const FOGContentId& Program,FName Role,int64 At,
        const TSharedPtr<FJsonObject>& Settlement,int64 Initial,FString& Error);
    bool ReadEnrollment(IOGWorldStore& Store,const FOGEntityId& Site,int64 At,
        bool& Found,FOGSettlementEnrollment& Out,FString& Error);
    bool Housing(const TSharedPtr<FJsonObject>& Settlement,FString& Error);
    bool HasRoom(const TSharedPtr<FJsonObject>& Settlement,int64 Addition);
}
