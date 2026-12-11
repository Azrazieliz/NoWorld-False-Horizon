#pragma once
#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"
#include "OGPersistentBodyHandoff.generated.h"

class UOGGameCoreSubsystem;
class UOGWorldSimulationReceiver;
class ULevel;

/** Explicit native lifetime adapter for a real independent body. Preserves the
 * same actor/components, ownership, rig, motion phase and equipment while a
 * streamed Location unloads. Destination placement remains the presence receiver. */
UCLASS(ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGPersistentBodyHandoffComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    /** Authored/native body classes opt in after ensuring their scene links are
     * actor-owned. A level script or an external staging anchor is not portable. */
    UPROPERTY(EditDefaultsOnly,BlueprintReadOnly) bool bSupportsPersistentLifetime=false;
    UPROPERTY(VisibleInstanceOnly,BlueprintReadOnly) FString Status;
    bool PreserveForUnloadingLevel(UOGWorldSimulationReceiver& Receiver,
        const FOGContentId& Package,const FGuid& CurrentRegionLease,FString& Error);
protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
private:
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    FGuid RetainedLease;
    FOGEntityId PreservedEntity;
    TArray<TWeakObjectPtr<AActor>> MigratedActors;
    bool bTransferring=false;
    void ReleaseSourceResidency();
    void HandleCanonicalRelease();
};
