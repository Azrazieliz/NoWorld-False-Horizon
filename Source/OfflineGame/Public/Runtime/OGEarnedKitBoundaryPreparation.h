#pragma once

#include "Combat/OGNativeKitAdmission.h"
#include "Combat/OGTurnBattle.h"
#include "Persistence/OGWorldStore.h"

class FOGOptionalPackageHost;

/** Prepared from one committed source observation. SourceConsumers keep new
 * definitions resident until the owning Core replaces its full encounter lease. */
struct OFFLINEGAME_API FOGPreparedEarnedKitBoundary
{
    TArray<FOGNativeEarnedKitAdmission> Admissions;
    TMap<FOGEntityId,FString> DeferredReasons;
    /** Native/physical action waits can clear without a content/source change. */
    TSet<FOGEntityId> BoundaryDeferredOwners;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> SourceConsumers;
private:
    friend class FOGEarnedKitBoundaryPreparation;
    const IOGWorldStore* Origin=nullptr;
    FOGCanonicalReadStamp ReadStamp;
    FOGTurnBattleState ExpectedState;
    FOGEntityId ReceiptId;
    int64 WorldTick=-1;
    int64 DefinitionRevision=-1;
    int64 LogSequence=-1;
    bool bPrepared=false;
};

/** Readonly source materialization before the owned encounter transaction.
 * The owning Core separately proves its last canonical receipt/participant and
 * physical contact boundary. This helper never mutates an encounter or save. */
class OFFLINEGAME_API FOGEarnedKitBoundaryPreparation
{
public:
    static bool Prepare(IOGWorldStore& Store,const FOGTurnBattle& Committed,
        const FOGEntityId& LastReceipt,int64 Tick,FOGOptionalPackageHost* Host,
        FOGPreparedEarnedKitBoundary& Out,FString& Error);
    static bool ValidateTransaction(const IOGWorldStore& Store,const FOGTurnBattle& Committed,
        const FOGEntityId& LastReceipt,int64 Tick,const FOGPreparedEarnedKitBoundary& Prepared,FString& Error);
private:
    friend class FOGPreparedVersionTransition;
    static bool MaterializeVersion(IOGWorldStore& Store,const FOGCombatUnitState& Before,
        const FOGContentId& Version,int64 Tick,FOGOptionalPackageHost* Host,
        FOGNativeEarnedKitAdmission& Out,TArray<TUniquePtr<FOGDefinitionConsumerLease>>& Leases,FString& Error);
};
