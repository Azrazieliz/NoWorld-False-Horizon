#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TimerManager.h"
#include "OGRenderedInitializationProbe.generated.h"

/** Opt-in read-only observation of the genuine Development game opening.
 * No authored World, player action, save import, or synthetic gameplay owner.
 * The Windows coordinator requires a fresh isolated save directory and writes
 * the exact run token before launching the game. Never created in Shipping.
 */
UCLASS()
class OFFLINEGAME_API UOGRenderedInitializationProbe final : public UWorldSubsystem
{
    GENERATED_BODY()
public:
    virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
    virtual void OnWorldBeginPlay(UWorld& InWorld) override;
    virtual void Deinitialize() override;

private:
    void Observe();
    void Finish(bool bSuccess, const FString& Reason);
    FString RunToken;
    FString RunDirectory;
    FString ScreenshotPath;
    FTimerHandle ObservationTimer;
    double DeadlineSeconds = 0.0;
    int32 ReadyObservations = 0;
    bool bScreenshotRequested = false;
    bool bFinished = false;
    FIntPoint CapturedViewportSize = FIntPoint::ZeroValue;
    FString ObservedMap;
};
