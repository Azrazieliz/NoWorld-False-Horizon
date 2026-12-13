#pragma once

#include "CoreMinimal.h"
#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"

class IOGWorldStore;

/** An exact package closure entry retained by one actual construction source.
 * These private source/receipt identities are not player-facing labels and do
 * not authenticate an installation or grant recovery/execution authority. */
struct OFFLINEGAME_API FOGDomainConstructionPackageSource
{
    FOGEntityId ReceiptId;
    FName Role;
    FString DefinitionSystem;
    FOGContentId DefinitionId;
    TArray<FString> DefinitionSources;
    FOGContentId PackageId;
    int32 Version=0;
    FString ContentHash;
};

struct OFFLINEGAME_API FOGDomainConstructionDependencySnapshot
{
    TArray<FOGDomainConstructionPackageSource> Sources;
    /** Full retained closure of affected constructions, not packages to disable. */
    TArray<FOGContentId> Packages;
    FString SourceWitness;
    bool bComplete=true;
    bool bHasRetainedReceipts=false;
    bool bHasCurrentMarkers=false;
};

/** Read-only recovery impact from canonical receipts and retained Concepts.
 * Uses no installed definitions, package activation, mechanical reconstruction,
 * or generated-power-ID inference. Missing/malformed retained proof is reported
 * as incomplete advisory evidence; it does not introduce a deactivation veto.
 * Database/read-consistency failures still return false. */
class OFFLINEGAME_API FOGDomainConstructionDependencies
{
public:
    static bool Read(IOGWorldStore& Store,int64 WorldTick,
        const TArray<FOGContentId>& AffectedPackages,
        FOGDomainConstructionDependencySnapshot& Out,FString& Error);
};

/** Private, read-only package impact from persisted gameplay sources. Active
 * host leases and canonical recovery checks remain the actual authorities. */
struct OFFLINEGAME_API FOGRetainedGameplayDependencies
{
    TArray<FOGContentId> Packages;
    FString SourceWitness;
    bool bComplete=true;
    bool bEncounter=false;
    bool bHistorical=false;
    bool bWorld=false;
    bool bActivity=false;
    bool bIdentity=false;
    bool Read(IOGWorldStore& Store,const TArray<FOGContentId>& Affected,FString& Error);
};
