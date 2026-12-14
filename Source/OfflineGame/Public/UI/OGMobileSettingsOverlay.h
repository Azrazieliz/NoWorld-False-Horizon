#pragma once

#include "Blueprint/UserWidget.h"
#include "OGMobileSettingsOverlay.generated.h"

class UButton;
class UCanvasPanel;
class UCanvasPanelSlot;
class UOverlay;
class UBorder;
class UTextBlock;
struct FOGSemanticCaptionProjection;

/** Local Settings entry and authored captions above the native presentation. */
UCLASS()
class UOGMobileSettingsOverlay : public UUserWidget
{
    GENERATED_BODY()

public:
    /** Project the actual laid-out SafeZone child into the HUD canvas, not Slate units. */
    bool ReadSafeCanvas(const FVector2D& Viewport, FVector2D& OutMin, FVector2D& OutMax) const;
    void UpdatePresentation(bool bShowSettings, const FOGSemanticCaptionProjection& Caption, bool bOnTitle=false);

protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeTick(const FGeometry& Geometry,float DeltaSeconds) override;
    virtual void NativeDestruct() override;

private:
    UFUNCTION() void OpenSettings();

    UPROPERTY(Transient) TObjectPtr<UCanvasPanel> SafeCanvas;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> CaptionPlacement;
    UPROPERTY(Transient) TObjectPtr<UOverlay> SettingsFrame;
    UPROPERTY(Transient) TObjectPtr<UButton> SettingsButton;
    UPROPERTY(Transient) TObjectPtr<UBorder> CaptionPanel;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> CaptionLine;
    float CaptionFontSize = 0.f;
    bool bContrastCaption = false;
    bool bTitlePlacement = false;
    FVector2D AppliedSize=FVector2D::ZeroVector;
};
