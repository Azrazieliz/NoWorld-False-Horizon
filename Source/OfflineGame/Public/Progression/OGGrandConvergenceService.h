#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGProgressionRecords.h"

class UOGGrandConvergenceDefinition;

/**
 * Identity-level finalization of multiple divergent Manifestations.
 *
 * The published character-specific rule resolves the actual set and result.
 * Caller-provided copies and labels are selection only; synthesis and
 * retirement share one canonical transaction.
 */
class FOGOptionalPackageHost;

class OFFLINEGAME_API FOGGrandConvergenceService
{
public:
    explicit FOGGrandConvergenceService(IOGWorldStore& InStore,FOGOptionalPackageHost* InPackageHost=nullptr)
        : Store(InStore), PackageHost(InPackageHost)
    {
    }

    bool PerformConvergence(
        FOGCharacterManifestationRecord ResultManifestation,
        const TArray<FOGEntityId>& SourceManifestationIds,
        const TArray<FOGContentId>& SourceLineageIds,
        const FOGContentId& RuleId,
        int64 WorldTick,
        const FString& StateJson,
        FOGEntityId& OutConvergenceId,
        FString& OutError);

    bool PerformConvergence(
        FOGCharacterManifestationRecord ResultManifestation,
        const TArray<FOGEntityId>& SourceManifestationIds,
        const TArray<FOGContentId>& SourceLineageIds,
        const FOGContentId& RuleId,
        int64 WorldTick,
        const FString& StateJson,
        bool bExplicitlyConfirmProtectedSources,
        FOGEntityId& OutConvergenceId,
        FString& OutError);

private:
    friend class FOGGrandConvergencePersistenceTest;
    friend class FOGProtectedManifestationConvergenceTest;
    bool PerformResolved(FOGCharacterManifestationRecord Result,
        const TArray<FOGEntityId>& Sources,const TArray<FOGContentId>& Lineages,
        const UOGGrandConvergenceDefinition& Rule,int64 Tick,const FString& StateJson,
        bool Confirm,FOGEntityId& Out,FString& Error);
    IOGWorldStore& Store;
    FOGOptionalPackageHost* PackageHost=nullptr;
};
