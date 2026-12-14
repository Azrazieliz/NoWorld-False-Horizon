#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGTerritoryStateRecords.h"
#include "World/OGSovereigntyDefinitions.h"

class FJsonObject;
class FOGOptionalPackageHost;

/**
 * Projects current/historical universal sovereignty state from real Territory
 * claims. Ruler and Overlord are the only universal sovereignty titles.
 *
 * Overlord qualification depends on systems reconciled later (personal Rank /
 * Authority plus actual high-order sovereignty), so that resolved boolean is an
 * input rather than an invented local score.
 */
class OFFLINEGAME_API FOGSovereigntyService
{
public:
    explicit FOGSovereigntyService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool RefreshSovereigntyState(
        const FOGEntityId& RulerId,
        int64 WorldTick,
        bool bMeetsOverlordRequirements,
        const FString& ScopeStateJson,
        FOGRulerSovereigntyStateRecord& OutState,
        FString& OutError);

    bool BuildFacts(const FOGEntityId& RulerId,int64 WorldTick,TSharedPtr<FJsonObject>& OutFacts,FString& OutError) const;
    bool RefreshFromRules(const FOGEntityId& RulerId,int64 WorldTick,
        FOGRulerSovereigntyStateRecord& OutState,FString& OutError,FOGOptionalPackageHost* Host=nullptr);
    bool SetMainTerritory(const FOGEntityId& RulerId,const FOGEntityId& TerritoryId,
        const FOGEntityId& RequestId,int64 WorldTick,FString& OutError);
    bool SetDelegation(const FOGSovereignDelegationRequest& Request,int64 WorldTick,FString& OutError);
    bool HasDelegatedPermission(const FOGEntityId& Superior,const FOGEntityId& Subordinate,
        const FOGEntityId& TerritoryId,FName Permission,int64 WorldTick,bool& bOutAllowed,FString& OutError) const;
    /** Retains each contract's original owner. NAME_None is the superior's
     * inherent contract-command relationship; named grants apply restrictions. */
    bool ListContractRulers(const FOGEntityId& RulerId,int64 WorldTick,FName Permission,
        TArray<FOGEntityId>& OutRulers,FString& OutError) const;
    bool CanCommandManifestation(const FOGEntityId& ActingRulerId,const FOGEntityId& ManifestationId,
        int64 WorldTick,FName Permission,bool& bOutAllowed,FString& OutError) const;
    bool ReadKnownSovereignty(const FOGEntityId& Observer,const FOGEntityId& Ruler,int64 WorldTick,
        bool& bOutKnown,FOGRulerSovereigntyStateRecord& OutState,FString& OutError) const;
    static bool RefreshAll(IOGWorldStore& Store,int64 WorldTick,FString& OutError,FOGOptionalPackageHost* Host=nullptr);

private:
    struct FGrantIndex;
    bool BuildIndexedFacts(const FGrantIndex&,const FOGEntityId&,int64,TSharedPtr<FJsonObject>&,FString&) const;
    bool RefreshIndexed(const FGrantIndex*,const FOGEntityId&,int64,FOGRulerSovereigntyStateRecord&,FString&,FOGOptionalPackageHost*);
    bool CheckGrantPath(const FGrantIndex&,const FOGEntityId&,const FOGEntityId&,const FOGEntityId&,FName,int64,bool&,FString&) const;
    static bool IsEffectiveState(FName ControlState);

    IOGWorldStore& Store;
};
