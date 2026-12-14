#pragma once

#include "Blueprint/UserWidget.h"
#include "World/OGWorldExplorationFocus.h"
#include "OGMobileSettingsOverlay.generated.h"

class UButton;
class UCanvasPanel;
class UScrollBox;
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
    /** Survives transient feedback expiry while this exact contact remains in view. */
    bool ShowManualReview(const FOGExplorationFocus& Focus,const FString& Prompt);
    void HideManualReview();
    bool CoversReviewPoint(const FVector2D& NormalizedPoint) const;
    void UpdatePresentation(bool bShowSettings, const FOGSemanticCaptionProjection& Caption, bool bOnTitle=false);

protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeTick(const FGeometry& Geometry,float DeltaSeconds) override;
    virtual void NativeDestruct() override;

private:
    UFUNCTION() void OpenSettings();
    void BuildManualReview();
    UFUNCTION() void PressContinue();
    UFUNCTION() void PressCancel();
    UFUNCTION() void CancelReview();
    UFUNCTION() void ContinueReview();
    void SubmitReview(bool bCancel);
    UPROPERTY(Transient) TObjectPtr<UOverlay> ReviewFrame;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> ReviewPlacement;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> ReviewScroll;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> ReviewMessage;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> ReviewButtonLabel;
    FOGExplorationFocus CurrentReview;
    FOGExplorationFocus PressedReview;
    FString ReviewTitle;
    bool bPressedCancel=false;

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
