#pragma once

#include "CoreMinimal.h"
#include "World/OGSovereigntyDefinitions.h"

class IOGWorldStore;
class FOGOptionalPackageHost;

struct OFFLINEGAME_API FOGDomainManagementResource
{
    FOGContentId Id;
    int64 Cost=0;
    int64 Balance=0;
};

/** An owned/secured holding's actual Core. No future qualification predicates
 * or unlearned foreign sovereign details are rendered by this projection. */
struct OFFLINEGAME_API FOGDomainCoreInspection
{
    FOGDomainCoreRecord Core;
    FOGTerritoryRecord Territory;
    FOGTerritoryDomainStateRecord Domain;
    bool bHasDomainState=false;
    FOGContentId ProfileId;
    FOGContentId ReserveResourceId;
    int64 StoredReserve=0;
    int64 ReserveDebt=0;
    int64 LastSettledWorldTick=0;
    TArray<FName> Conditions;
    TArray<FOGDomainCoreConceptRecord> Concepts;
    TArray<FOGDomainOperationRule> Operations;
    FString SourceWitness;
};

/** Intent review, not an execution grant. Fixed authored costs are exact;
 * Reserve accrual and all mechanical eligibility settle in the existing command. */
struct OFFLINEGAME_API FOGDomainOperationReview
{
    FOGEntityId ActorId,CoreId,TargetId;
    FOGContentId OperationId;
    EOGDomainOperationKind Kind=EOGDomainOperationKind::Evolve;
    TArray<FOGDomainManagementResource> Resources;
    FOGContentId ReserveResourceId;
    int64 ReserveCost=0,StoredReserve=0,ReserveDebt=0;
    bool bAllowsOverdraw=false;
    FOGLargeNumber OverdrawDamage;
    FOGLargeNumber DurabilityChange;
    FOGLargeNumber NewMaximumDurability;
    bool bMayRequest=false;
    FName BlockedReason;
    FString Witness;
};

struct OFFLINEGAME_API FOGDomainGenesisReview
{
    FOGEntityId ActorId,TerritoryId;
    FOGContentId ProfileId;
    FOGLargeNumber InitialDurability;
    bool bAvailable=false;
    FString Witness;
};

/** Read-only adapters beside the existing Domain execution helpers. They never
 * accrue Reserve, create receipts, spend resources, advance phases or activate
 * a Domain. Actual mutations remain ExecuteWorldStrategicCommand operations. */
struct OFFLINEGAME_API FOGDomainManagement
{
    static bool Inspect(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGEntityId& Ruler,const FOGEntityId& Core,int64 Tick,
        FOGDomainCoreInspection& Out,FString& Error);
    static bool ReviewOperation(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGEntityId& Ruler,const FOGEntityId& Core,const FOGContentId& Operation,
        const FOGEntityId& Target,int64 Tick,FOGDomainOperationReview& Out,FString& Error);
    static bool ReviewGenesis(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGEntityId& Ruler,const FOGEntityId& Territory,const FOGContentId& Profile,
        int64 Tick,FOGDomainGenesisReview& Out,FString& Error);
};
