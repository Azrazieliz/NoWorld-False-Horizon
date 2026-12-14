#pragma once

#include "World/OGSettlementCharter.h"

class UOGSettlementProjectDefinition;
class UOGSettlementFacilityDefinition;
class UOGCivilizationDevelopmentDefinition;
struct FOGProjectRecord;
struct FOGStrategicRuleContext;

namespace OGSettlementIndustry
{
    /** A productive undertaking is considered only at the existing decision
     * boundary. Lack of support, changed physical state or an outstanding
     * order is an ineligible choice, not a failed canonical clock. */
    bool Prepare(IOGWorldStore& Store,const UOGSettlementProjectDefinition& Project,
        const FOGContentId& Program,const FOGEntityId& Civilization,const FOGEntityId& Territory,
        const FOGEntityId& Site,const FOGContentId& Decision,const TSharedPtr<FJsonObject>& Settlement,
        const TSharedPtr<FJsonObject>& History,int64 Tick,FOGSettlementEnrollment& Enrollment,
        bool& Eligible,FString& Error);
    bool Revalidate(IOGWorldStore& Store,const FOGProjectRecord& Project,const TSharedPtr<FJsonObject>& Payload,
        FOGStrategicRuleContext& Context,FString* Unmet,FString& Error);

    struct FInstallation
    {
        const UOGSettlementFacilityDefinition* Definition=nullptr;
        FOGEntityId Slot,Facility,Physical,Controller;
        bool Active=false;
    };

    /** Stack-local working set for one existing development boundary. No
     * worker queue, simulation clock, or long-lived definition references. */
    struct FWorksite
    {
        FOGSettlementEnrollment Enrollment;
        TArray<FInstallation> Installations;
        int64 ResidentsAtObservation=0;
        bool Dirty=true;
        bool PreviouslyInTerritory=false;
        bool Observe(IOGWorldStore& Store,int64 Tick,const TSharedPtr<FJsonObject>& Settlement,FString& Error);
        bool Allocate(IOGWorldStore& Store,const FOGStrategicRuleContext& Context,
            const TSharedPtr<FJsonObject>& Settlement,FString& Error);
    };
    bool Open(IOGWorldStore& Store,const UOGCivilizationDevelopmentDefinition& Definition,
        const FOGEntityId& Civilization,const FOGEntityId& Territory,int64 Tick,const TMap<FName,FOGEntityId>& Roles,
        const TMap<FOGEntityId,TSharedPtr<FJsonObject>>& Settlements,TMap<FOGEntityId,FWorksite>& Out,FString& Error);
    struct FStaffing
    {
        FOGEntityId Charter,Civilization,Territory,Receipt;
        FString Blocked;
    };
    bool ReadStaffing(IOGWorldStore& Store,const UOGSettlementFacilityDefinition& Definition,
        const FOGEntityId& Physical,int64 Start,FOGStrategicRuleContext& Context,FStaffing& Out,FString& Error);
}
