#pragma once

#include "World/OGStrategicRuleExecution.h"

namespace OGIndividualDecision
{
/** One authenticated action source. A legacy predicate retains its authored
 * priority. An explicit decision envelope can vary that priority without
 * ever granting eligibility, authority, perception or effect permission. */
struct FPolicy
{
    struct FPreference
    {
        TSharedPtr<FJsonObject> When;
        int32 Priority=0;
    };

    TSharedPtr<FJsonObject> Eligible;
    TArray<FPreference> Preferences;
    bool Read(const FString& Source,FString& Error);
    bool Rank(IOGWorldStore& Store,FOGStrategicRuleContext& Candidate,int32 DefaultPriority,int32& Priority,FString& Error) const;
};

/** Project only the pending actor's own operational result. No transcript,
 * failure diagnostics, other participant's state or hidden effect payload. */
bool ProjectFeedback(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& State,FOGStrategicRuleContext& Context,FString& Error);
}
