#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "OGImmersiveControls.generated.h"

class UCanvasPanel;
class UOGImmersivePresentationSubsystem;
class UOGImmersiveControls;
class UUserWidget;
class UTextBlock;

UCLASS()
class OFFLINEGAME_API UOGImmersiveWidgetHost final : public UUserWidget
{
    GENERATED_BODY()

public:
    bool Mount(UUserWidget* Widget, int32 Z);
    void Unmount(UUserWidget* Widget);

protected:
    virtual void NativeOnInitialized() override;

private:
    UPROPERTY(Transient) TObjectPtr<UCanvasPanel> Layers;
};

UCLASS()
class OFFLINEGAME_API UOGImmersiveReticle final : public UUserWidget
{
    GENERATED_BODY()

protected:
    virtual void NativeOnInitialized() override;
};

UCLASS()
class OFFLINEGAME_API UOGImmersiveControlButton final : public UButton
{
    GENERATED_BODY()

public:
    UPROPERTY(Transient) TObjectPtr<UOGImmersiveControls> Menu;
    FName Command;
    UFUNCTION() void Execute();
};

/** Native controls for the local presentation; dispatches World actions through the real HUD. */
UCLASS()
class OFFLINEGAME_API UOGImmersiveControls final : public UUserWidget
{
    GENERATED_BODY()

public:
    void SetPresentationStatus(const FString& Status);
    void RefreshLabels();
    void Execute(FName Command);

protected:
    virtual void NativeOnInitialized() override;

    virtual void NativeTick(const FGeometry& MyGeometry, float DeltaSeconds) override;

private:
    void RefreshWorldActions();
    float RefreshDelay = 0.f;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> StatusLine;
    UPROPERTY(Transient) TMap<FName, TObjectPtr<UTextBlock>> Labels;
};
