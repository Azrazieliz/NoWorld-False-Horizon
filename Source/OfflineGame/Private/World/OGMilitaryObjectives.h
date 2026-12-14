#pragma once

#include "World/OGMilitaryExecutionDefinition.h"

class FJsonObject;
class IOGWorldStore;

namespace OGMilitaryObjectives
{
    bool Validate(const FOGMilitaryOperationPlan& Plan,FString& Error);
    bool ReadIntent(const TSharedPtr<FJsonObject>& Body,FOGMilitaryOperationRequest& R,FString& Error);
    FString Fingerprint(const FString& Value);
    /** Read-only. The returned binding can be put on the ordinary review or
     * the original operation, never used to materialize an objective alone. */
    bool Choose(IOGWorldStore& Store,const FOGMilitaryOperationRequest& R,const FOGMilitaryOperationPlan& Plan,
        const FOGWarRecord& War,int64 At,TSharedPtr<FJsonObject>& Choice,FString& Denied,FString& Error);
    bool RejoinUnpaid(IOGWorldStore& Store,const FOGMilitaryOperationRequest& R,const TSharedPtr<FJsonObject>& State,
        int64 At,FString& Denied,FString& Error);
    bool PublishPaid(IOGWorldStore& Store,const FOGEntityId& Operation,const TSharedPtr<FJsonObject>& State,
        const TSharedPtr<FJsonObject>& Payload,FString& Error);
    bool Resolve(IOGWorldStore& Store,const FOGEntityId& Operation,const FOGEntityId& Cause,
        const TSharedPtr<FJsonObject>& State,const FOGMilitaryOutcomeRule& Selected,
        const TSharedPtr<FJsonObject>& Payload,bool& Changed,FString& Error);
}
