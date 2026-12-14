#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/OGSharedPoseAdaptation.h"
#include "OGSharedCookedMotionAnimInstance.generated.h"

class UOGSharedMotionControllerComponent;

/** One native evaluator for authentic cooked shared sequences. The engine's
 * ordinary sequence evaluator retains curves, attributes and source pose;
 * authored anatomical adaptation runs on its actual output. */
UCLASS(Transient,NotBlueprintable)
class OFFLINEGAME_API UOGSharedCookedMotionAnimInstance : public UAnimSingleNodeInstance
{
    GENERATED_BODY()
public:
    explicit UOGSharedCookedMotionAnimInstance(const FObjectInitializer& Initializer);
    void BindSharedMotion(UOGSharedMotionControllerComponent* Motion,uint64 Generation);
    bool OwnsSharedMotion(const UOGSharedMotionControllerComponent* Motion,uint64 Generation) const;
    bool CaptureAdaptation(FOGSharedPoseFrame& Out,FString& Error);
    bool CaptureExpression(FOGSharedPoseFrame& Out,FString& Error);
    UPROPERTY(BlueprintReadOnly,Category="Animation|Adaptation") FString AdaptationStatus;
    virtual void NativePostEvaluateAnimation() override;
protected:
    virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
    virtual void DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy) override;
private:
    TWeakObjectPtr<UOGSharedMotionControllerComponent> Controller;
    uint64 SourceGeneration=0;
};
