#pragma once

#include "World/OGSettlementCharter.h"

class UOGSettlementProjectDefinition;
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
}
