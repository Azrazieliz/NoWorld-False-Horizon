#include "UI/OGMobileSettingsOverlay.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/TextBlock.h"
#include "GameFramework/PlayerController.h"
#include "Runtime/OGSemanticAudioRuntime.h"
#include "Components/SafeZone.h"
#include "UI/OGNativeUiStyle.h"
#include "World/OGStartingRegionPresentation.h"

void UOGMobileSettingsOverlay::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    if (!WidgetTree) return;

    auto* Safe=WidgetTree->ConstructWidget<USafeZone>();
    Safe->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    WidgetTree->RootWidget=Safe;
    auto* Root = WidgetTree->ConstructWidget<UCanvasPanel>();
    SafeCanvas=Root;
    Safe->AddChild(Root);
    SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    Root->SetVisibility(ESlateVisibility::SelfHitTestInvisible);

    SettingsButton = WidgetTree->ConstructWidget<UButton>();
    FOGNativeUiStyle::SkinButton(*SettingsButton);
    SettingsButton->SetTouchMethod(EButtonTouchMethod::PreciseTap);
    auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
    Label->SetText(NSLOCTEXT("OGMobileSettings", "Open", "Settings"));
    FOGNativeUiStyle::StyleText(*Label,EOGNativeTextRole::Body,true);
    Label->SetJustification(ETextJustify::Center);
    Label->SetColorAndOpacity(FSlateColor(FLinearColor::White));
    Label->SetVisibility(ESlateVisibility::HitTestInvisible);
    SettingsButton->AddChild(Label);
    SettingsButton->OnClicked.AddDynamic(this, &ThisClass::OpenSettings);
    SettingsFrame=FOGNativeUiStyle::Surface(*WidgetTree,SettingsButton,EOGNativeSurface::Action);
    auto* SettingsSlot = Root->AddChildToCanvas(SettingsFrame);
    SettingsSlot->SetAnchors(FAnchors(1.f, 0.f));
    SettingsSlot->SetAlignment(FVector2D(1.f, 0.f));
    SettingsSlot->SetPosition(FVector2D(-18.f, 16.f));
    SettingsSlot->SetSize(FVector2D(124.f, 52.f));
    SettingsFrame->SetVisibility(ESlateVisibility::Collapsed);

    auto* CaptionArea = WidgetTree->ConstructWidget<UOverlay>();
    CaptionArea->SetVisibility(ESlateVisibility::HitTestInvisible);
    auto* CaptionSlot = Root->AddChildToCanvas(CaptionArea);
    CaptionPlacement=CaptionSlot;
    CaptionSlot->SetAnchors(FAnchors(.20f, .55f, .80f, .82f));
    CaptionSlot->SetOffsets(FMargin(0.f));
    CaptionPanel = WidgetTree->ConstructWidget<UBorder>();
    CaptionPanel->SetPadding(FMargin(12.f, 6.f));
    CaptionPanel->SetVisibility(ESlateVisibility::Collapsed);
    auto* CaptionAlignment = CaptionArea->AddChildToOverlay(CaptionPanel);
    CaptionAlignment->SetHorizontalAlignment(HAlign_Fill);
    CaptionAlignment->SetVerticalAlignment(VAlign_Bottom);
    CaptionLine = WidgetTree->ConstructWidget<UTextBlock>();
    CaptionLine->SetAutoWrapText(true);
    CaptionLine->SetWrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
    CaptionLine->SetShadowOffset(FVector2D(0.f,1.f));
    CaptionLine->SetShadowColorAndOpacity(FLinearColor(0,0,0,.9f));
    CaptionLine->SetJustification(ETextJustify::Center);
    CaptionLine->SetColorAndOpacity(FSlateColor(FLinearColor::White));
    CaptionPanel->SetContent(CaptionLine);
}

void UOGMobileSettingsOverlay::NativeDestruct()
{
    if (SettingsFrame) SettingsFrame->SetVisibility(ESlateVisibility::Collapsed);
    if (CaptionPanel) CaptionPanel->SetVisibility(ESlateVisibility::Collapsed);
    if (CaptionLine) CaptionLine->SetText(FText::GetEmpty());
    AppliedSize=FVector2D::ZeroVector;
    Super::NativeDestruct();
}

void UOGMobileSettingsOverlay::NativeTick(const FGeometry& Geometry,float DeltaSeconds)
{
    Super::NativeTick(Geometry,DeltaSeconds);
    if (!SafeCanvas || !CaptionPlacement || !CaptionLine) return;
    const FVector2D Size=SafeCanvas->GetCachedGeometry().GetLocalSize();
    if (Size.X<=0.f || Size.Y<=0.f || Size.Equals(AppliedSize,1.f)) return;
    AppliedSize=Size;
    const bool bWide=Size.X>=Size.Y;
    const FAnchors Region=bTitlePlacement
        ? (bWide?FAnchors(.04f,.62f,.49f,.93f):FAnchors(.07f,.13f,.93f,.29f))
        : (bWide?FAnchors(.18f,.45f,.82f,.76f):FAnchors(.05f,.51f,.95f,.79f));
    CaptionPlacement->SetAnchors(Region);
    CaptionPlacement->SetOffsets(FMargin(0.f));
    CaptionLine->SetWrapTextAt(FMath::Max(1.f,static_cast<float>(Size.X*(Region.Maximum.X-Region.Minimum.X))-24.f));
}

void UOGMobileSettingsOverlay::UpdatePresentation(bool bShowSettings,
    const FOGSemanticCaptionProjection& Caption,bool bOnTitle)
{
    if (!SettingsButton || !SettingsFrame || !CaptionPanel || !CaptionLine) return;
    if (bTitlePlacement!=bOnTitle) { bTitlePlacement=bOnTitle; AppliedSize=FVector2D::ZeroVector; }
    SettingsFrame->SetVisibility(bShowSettings ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
    const bool bVisible=Caption.bVisible && !Caption.Text.IsEmpty();
    CaptionPanel->SetVisibility(bVisible ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
    if (!bVisible)
    {
        if (!CaptionLine->GetText().IsEmpty()) CaptionLine->SetText(FText::GetEmpty());
        return;
    }

    const FText Text = Caption.Speaker.IsEmpty() ? Caption.Text : FText::Format(
        NSLOCTEXT("OGMobileSettings", "CaptionWithSpeaker", "{0}: {1}"), Caption.Speaker, Caption.Text);
    if (!CaptionLine->GetText().EqualTo(Text)) CaptionLine->SetText(Text);

    const float Size = (Caption.Presentation == TEXT("large") ? 28.f : 22.f) *
        (Caption.Readability == TEXT("large_text") ? 1.12f : 1.f);
    const bool bHighContrast = Caption.Presentation == TEXT("high_contrast") ||
        Caption.Readability == TEXT("high_contrast");
    if (CaptionFontSize != Size || bContrastCaption != bHighContrast)
    {
        CaptionFontSize = Size;
        bContrastCaption = bHighContrast;
        auto Font=FOGNativeUiStyle::Typography(EOGNativeTextRole::Body,bHighContrast);
        Font.Size=FMath::RoundToInt(Size);
        CaptionLine->SetFont(Font);
        CaptionPanel->SetBrushColor(FLinearColor(.01f, .015f, .02f, bHighContrast ? .98f : .80f));
    }
}

void UOGMobileSettingsOverlay::OpenSettings()
{
    if (!IsInViewport() || !IsVisible() || !SettingsFrame || !SettingsFrame->IsVisible()) return;
    if (auto* PC = GetOwningPlayer())
        if (auto* Hud = Cast<AOGWorldPresentationHud>(PC->GetHUD()))
            Hud->NotifyHitBoxClick(TEXT("OG.Settings.Toggle"));
}
