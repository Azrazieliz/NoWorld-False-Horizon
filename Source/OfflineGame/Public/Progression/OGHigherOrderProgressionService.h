#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGProgressionRecords.h"

class FOGOptionalPackageHost;

/**
 * Explicit persistence for irreversible Transcendence and higher-order personal
 * reality expressions. Qualification/proof generation is content/history driven
 * and supplied already resolved; no universal hidden quest checklist is encoded.
 */
class OFFLINEGAME_API FOGHigherOrderProgressionService
{
public:
    explicit FOGHigherOrderProgressionService(IOGWorldStore& InStore,FOGOptionalPackageHost* InPackageHost=nullptr)
        : Store(InStore), PackageHost(InPackageHost)
    {
    }

    bool CommitValidatedTranscendence(
        const FOGEntityTranscendenceStateRecord& State,
        FString& OutError);

    bool UnlockOrEvolveWorldFantasm(
        const FOGManifestationWorldFantasmStateRecord& State,
        FString& OutError);

    bool UnlockOrEvolveProtagonistWorldManifestation(
        const FOGProtagonistWorldManifestationStateRecord& State,
        FString& OutError);

private:
    friend class FOGCharacterDevelopmentService;
    // The issuing development transaction supplies its already written
    // canonical promotion receipt, never an arbitrary grant request.
    bool AcquireWorldFantasmFromDevelopment(const FOGEntityId& Copy,const FOGEntityId& Promotion,
        int64 Tick,FString& Error);
    friend class FOGGrandConvergenceService;
    bool AcquireWorldFantasmFromConvergence(const FOGEntityId& Copy,const FOGEntityId& Convergence,
        const FOGEntityId& Cause,int64 Tick,FString& Error);
    bool GrantFirstWorldFantasmFromAttestedMR(const FOGCharacterManifestationRecord& Copy,const FOGEntityId& Cause,
        int64 Tick,FString& Error);
    IOGWorldStore& Store;
    FOGOptionalPackageHost* PackageHost=nullptr;
};
