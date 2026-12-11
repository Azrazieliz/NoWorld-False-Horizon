#pragma once

#include "Components/BoxComponent.h"
#include "Content/OGContentId.h"
#include "OGWorldExplorationPoint.generated.h"

/** An authored interaction volume in an already admitted World package.
 * Its actual overlap and registered body supply physical evidence. */
UCLASS(ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGWorldExplorationPoint : public UBoxComponent
{
    GENERATED_BODY()
public:
    UOGWorldExplorationPoint();
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Exploration") FOGContentId DefinitionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Exploration") bool bArrivalPoint=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Exploration") bool bActivateOnOverlap=false;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="Exploration") FString Status;
    UFUNCTION(BlueprintCallable,Category="Exploration") bool ActivateFor(AActor* Participant);
protected:
    virtual void BeginPlay() override;
private:
    UFUNCTION() void Entered(UPrimitiveComponent*,AActor*,UPrimitiveComponent*,int32,bool,const FHitResult&);
    UFUNCTION() void Departed(UPrimitiveComponent*,AActor*,UPrimitiveComponent*,int32);
};
