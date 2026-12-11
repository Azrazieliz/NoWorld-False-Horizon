#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "World/OGWorldTimeService.h"

class FJsonObject;
class IOGWorldStore;
class FOGOptionalPackageHost;
class UOGReusableDefinition;
class FOGDefinitionConsumerLease;

/** Synchronous canonical execution context; no optional package is fabricated. */
class OFFLINEGAME_API FOGStrategicDefinitionScope
{
public:
    FOGStrategicDefinitionScope(IOGWorldStore& Store,FOGOptionalPackageHost* Host,TOptional<bool> bOffline={});
    ~FOGStrategicDefinitionScope();
private:
    IOGWorldStore* PreviousStore=nullptr;
    FOGOptionalPackageHost* PreviousHost=nullptr;
    bool bPreviousOffline=false;
};

/** Values selected by a gameplay service, never authority supplied by UI labels. */
struct OFFLINEGAME_API FOGStrategicRuleContext
{
    FOGEntityId ActorId, SubjectId, TargetId, LocationId, TerritoryId;
    int64 WorldTick=0;
    TMap<FName,FOGEntityId> Bindings;
    TSharedPtr<FJsonObject> Facts;
    TSharedPtr<FJsonObject> Evidence;
    FOGOptionalPackageHost* PackageHost=nullptr;
};

/** Shared authored predicates over the existing canonical stores and constitution.
 * No balancing policy, simulation clock, inferred capability or mutable truth cache. */
class OFFLINEGAME_API FOGStrategicRuleExecution
{
public:
    static bool Evaluate(IOGWorldStore& Store,const FString& PredicateJson,
        const FOGStrategicRuleContext& Context,bool& bSatisfied,FString& Error);
    static bool Evaluate(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& Predicate,
        const FOGStrategicRuleContext& Context,bool& bSatisfied,FString& Error);
    static bool ValidatePredicate(const FString& PredicateJson,FString& Error);
    static bool IsOfflineResolution(const IOGWorldStore& Store);
    static FOGEntityId ResolveEntity(const FString& Binding,const FOGStrategicRuleContext& Context);
    /** Exact installed calendar identity, with an explicit existing-clock fallback. */
    static FOGCalendarElapsedResolver CalendarResolver(const FOGCalendarElapsedResolver& Fallback={});
    /** An owning runtime can retain the exact already-acquired source lease
     * with its accepted state. Acquisition authority and source checks are
     * identical to ordinary provenance capture. */
    static bool CaptureDefinitionProvenance(IOGWorldStore& Store,UOGReusableDefinition& Definition,
        FOGOptionalPackageHost* Host,TSharedPtr<FJsonObject>& Out,FString& Error,
        TUniquePtr<FOGDefinitionConsumerLease>* RetainedConsumer=nullptr);
};
