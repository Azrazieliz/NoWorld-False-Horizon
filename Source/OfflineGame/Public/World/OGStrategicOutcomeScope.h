#pragma once

#include "World/OGStrategicRuleExecution.h"
#include "World/OGWorldStrategicEventDefinition.h"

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
    /** Read-only nested authored execution assessment. The supplied source
     * projection must be the same payload the parent producer will commit.
     * The parent envelope covers the complete phase; child rules cannot exceed
     * it or silently substitute another affected sovereign. */
    static bool CollectEffectConsequences(IOGWorldStore& Store,const TArray<FOGWorldStrategicEventEffect>& Effects,
        const FOGStrategicRuleContext& Context,const FOGEntityId& SourcePrimary,
        const TSharedPtr<FJsonObject>& SourcePayload,int32 RequestedEnvelopeBps,int32 MaximumEnvelopeBps,
        bool bProtectedEnvelope,TArray<TSharedPtr<FJsonValue>>& InOutScopes,FString& Error,
        FOGOptionalPackageHost* Host=nullptr);
};
