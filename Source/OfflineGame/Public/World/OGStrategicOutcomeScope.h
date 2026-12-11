#pragma once

#include "World/OGStrategicRuleExecution.h"

class FJsonValue;

/** Scope discovery is read-only. The canonical clock remains the sole owner
 * of cumulative offline consequence budgets and deferral decisions. */
class OFFLINEGAME_API FOGStrategicOutcomeScope
{
public:
    static bool ResolveArray(const FString& Json, const FOGStrategicRuleContext& Context,
        TArray<TSharedPtr<FJsonValue>>& Out, FString& Error);
    static bool HasDestructiveOutcome(const FString& Json, bool& bOutDestructive, FString& Error);
    static bool CollectSovereigns(IOGWorldStore& Store, const TArray<TSharedPtr<FJsonValue>>& Outcomes,
        int64 Tick, TSet<FOGEntityId>& Out, FString& Error);
};
