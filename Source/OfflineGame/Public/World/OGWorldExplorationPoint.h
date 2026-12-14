#pragma once

#include "Components/BoxComponent.h"
#include "Content/OGContentId.h"
#include "World/OGWorldExplorationFocus.h"
#include "OGWorldExplorationPoint.generated.h"

class UOGWorldConstructionComponent;
class UOGWorldLandmarkDefinition;

/** An authored interaction volume in an already admitted World package.
 * Its actual overlap and registered body supply physical evidence. */
UCLASS(ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGWorldExplorationPoint : public UBoxComponent
{
    GENERATED_BODY()
public:
    UOGWorldExplorationPoint();
    /** Dismiss exactly the visible review. This never begins, cancels or
     * settles a canonical operation and cannot consume resources. */
    void CancelManualFocus(const FOGExplorationFocus& Presented);
    bool CycleExplorationFocus(const FOGExplorationFocus& Presented);
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Exploration") FOGContentId DefinitionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Exploration") bool bArrivalPoint=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Exploration") bool bActivateOnOverlap=false;
    /** A public interaction verb, not a discovery, destination or reward. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Exploration") FText ManualPrompt;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Exploration") int32 FocusPriority=0;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="Exploration") FString Status;
    UFUNCTION(BlueprintCallable,Category="Exploration") bool ActivateFor(AActor* Participant);
protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
private:
    friend class AOGWorldPrototypeCharacter;
    friend class UOGWorldSimulationReceiver;
    friend class UOGWorldConstructionComponent;
    TWeakObjectPtr<UOGWorldConstructionComponent> Construction;
    TWeakObjectPtr<UOGWorldLandmarkDefinition> LandmarkAction;
    FOGLandmarkBinding Landmark;
    uint64 ConstructionGeneration=0;
    int32 LandmarkSlot=INDEX_NONE;
    FTransform LandmarkInstance;
    // HUD-only hint, never a command witness. Each activation rechecks the
    // actual canonical operation under its own transaction.
    mutable FOGExplorationFocus CachedApproach;
    mutable int64 ApproachTick=-1;
    mutable uint64 ApproachGeneration=0;
    mutable bool bCanApproach=false;
    mutable int64 Earliest=-1;
    FOGExplorationFocus Review;
    uint64 ContactRevision=0;
    FString DescribeManualFocus(FOGExplorationFocus& Out) const;
    bool DescribeApproach(FOGExplorationFocus& Out) const;
    bool ActivateNative(AActor* Participant,const FOGEntityId* PresentedOperation,const FOGEntityId* DispatchOwner=nullptr);
    void UseManualFocus(AActor* Participant,const FOGExplorationFocus& Focus,FString& Feedback);
    UFUNCTION() void Entered(UPrimitiveComponent*,AActor*,UPrimitiveComponent*,int32,bool,const FHitResult&);
    UFUNCTION() void Departed(UPrimitiveComponent*,AActor*,UPrimitiveComponent*,int32);
};
