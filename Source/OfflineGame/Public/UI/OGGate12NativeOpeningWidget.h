#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "OGGate12NativeOpeningWidget.generated.h"

class UCanvasPanel;
class UCanvasPanelSlot;
class UVerticalBox;
class USizeBox;
class UScrollBox;
class UProgressBar;
class UTextBlock;
class UOGNativePresentationBackdrop;
struct FOGSemanticCaptionProjection;
class UOGGate12OpeningActionButton;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(
    FOGGate12NativeOpeningAction, FName, Action);

/**
 * Native opening controls over independently installed presentation content.
 * Optional scenery has no authority over World creation, saves, or player actions.
 */
UCLASS()
class OFFLINEGAME_API UOGGate12NativeOpeningWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    UPROPERTY(BlueprintAssignable, Category="NoWorld|Opening")
    FOGGate12NativeOpeningAction OnOpeningAction;

    UFUNCTION(BlueprintCallable, Category="NoWorld|Opening")
    void RefreshOpening(bool bExistingOwnedRuler, bool bHasWorldSave,
                        bool bRecoverable, bool bImportAvailable,
                        bool bReducedMotion, FName CurrentPage);
    void RefreshContinuity(const FText& Description,bool Terminal,const FString& Feedback);

    UFUNCTION()
    void DispatchNativeAction(FName Action);
    void HandleBack();
    FOGSemanticCaptionProjection ReadTitleCaption() const;
    bool AcceptsOpeningButton(const UOGGate12OpeningActionButton& Button) const;

protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeConstruct() override;
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key) override;
    virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

private:
    void BuildRoot();
    void RebuildMenu();
    void AddTopUtilityIcon(UCanvasPanel* Canvas, FName Action,
        const FString& Glyph, const FString& Description, float RightAnchor,
        TObjectPtr<UOGGate12OpeningActionButton>& OutButton);
    void AddAction(const FString& Caption, FName Action,
                   bool bEnabled, bool bPrimary=false);
    uint64 MenuGeneration=0;
    bool bDispatching=false;
    bool bRestoreSafeFocus=false;
    bool bWorldOptions=false;
    float SceneWaitSeconds=0.f;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanel> SafeCanvas;
    UPROPERTY(Transient) TObjectPtr<UOGGate12OpeningActionButton> DefaultAction;
    bool bHasRuler = false;
    bool bHasSave = false;
    bool bHasRecovery = false;
    bool bHasImport = false;
    bool bReducedMotion = false;
    bool bTerminalLife=false;
    FText ContinuityDescription;
    FString ContinuityFeedback;
    FName Page = FName(TEXT("main"));

    FVector2D LastOpeningSize=FVector2D::ZeroVector;
    float TitleRevealElapsed=0.f;
    UPROPERTY(Transient) TObjectPtr<UScrollBox> MenuScroll;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Wordmark;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Subtitle;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> SceneStatus;
    UPROPERTY(Transient) TObjectPtr<UProgressBar> SceneProgress;
    UPROPERTY(Transient) TObjectPtr<UVerticalBox> Menu;
    UPROPERTY(Transient) TObjectPtr<UOGNativePresentationBackdrop> PresentationBackdrop;
    UPROPERTY(Transient) TObjectPtr<UOGGate12OpeningActionButton> RecoveryIcon;
    UPROPERTY(Transient) TObjectPtr<UOGGate12OpeningActionButton> SettingsIcon;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> MenuSlot;
    UPROPERTY(Transient) TObjectPtr<USizeBox> MenuWidthConstraint;
    UPROPERTY(Transient) TObjectPtr<UCanvasPanelSlot> TitleSlot;
    UPROPERTY(Transient) TObjectPtr<USizeBox> TitleWidthConstraint;
};

UCLASS()
class OFFLINEGAME_API UOGGate12OpeningActionButton : public UButton
{
    GENERATED_BODY()
public:
    UPROPERTY(Transient) TObjectPtr<UOGGate12NativeOpeningWidget> Opening;
    UPROPERTY() FName Action;
    uint64 MenuGeneration=0;
    UFUNCTION() void InvokeOpeningAction();
};
