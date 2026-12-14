#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"

class FJsonObject;
class UOGIndividualLifecycleRuleDefinition;
struct FOGStrategicRuleContext;
struct FOGWorldIndividualView;

namespace OGContinuityAdmission
{
    /** Resolve the exact source participant. Never infer one from order. */
    FOGEntityId Participant(const FString& Binding,const FOGWorldEvent& Source,
        const TSharedPtr<FJsonObject>& Payload,const FOGEntityId& Subject);

    /** Project the already-qualified route for both the offline protection
     * boundary and the actual consequence. This does not execute effects. */
    bool Project(const UOGIndividualLifecycleRuleDefinition& Rule,const FOGWorldIndividualView& Before,
        const FOGStrategicRuleContext& Context,const TSharedPtr<FJsonObject>& Payload,
        TArray<FOGEntityId>* Related,FString& Error);

    /** A retained selection is historical evidence, not a new grant. No
     * installed definitions or present-day ownership are consulted here. */
    bool Verify(const IOGWorldStore& Store,const FOGWorldEvent& Event,
        const TSharedPtr<FJsonObject>& Payload,FString& Error);
    bool ReopenLatest(const IOGWorldStore& Store,const FOGEntityId& Subject,int64 Updated,
        const TSharedPtr<FJsonObject>& Life,FString& Error);
}
