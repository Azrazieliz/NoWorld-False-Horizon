#include "UI/OGGate12NativeOpeningWidget.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "UI/OGNativePresentationBackdrop.h"
#include "UI/OGNativeUiStyle.h"
#include "Misc/ScopeExit.h"
#include "InputCoreTypes.h"
#include "GameFramework/PlayerController.h"
#include "World/OGStartingRegionPresentation.h"

#include "UI/OGGate12GothicChromeWidget.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/ButtonSlot.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/SafeZone.h"
#include "Components/SizeBox.h"
#include "Components/ScrollBox.h"
#include "Components/ProgressBar.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"

namespace
{
const FLinearColor OrnamentGold(.71f,.56f,.33f,1.0f);
const FLinearColor OpeningTextColor(.91f,.89f,.85f,1.0f);
const FLinearColor Muted(.65f,.62f,.68f,1.0f);
// One licensed, bundled title face in both Opening and Ruler Mode.
// Do not use a machine-local Windows font; Android must package this OFL file.
FSlateFontInfo OpeningDisplay(int32 Size)
{
    return FSlateFontInfo(
        FPaths::ProjectContentDir() / TEXT("Slate/Fonts/Cinzel-Bold.ttf"),
        static_cast<float>(Size));
}
}

void UOGGate12OpeningActionButton::InvokeOpeningAction()
{
    if (Opening && GetIsEnabled() && Opening->AcceptsOpeningButton(*this))
        Opening->DispatchNativeAction(Action);
}

void UOGGate12NativeOpeningWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    SetIsFocusable(true);
    BuildRoot();
}

void UOGGate12NativeOpeningWidget::NativeConstruct()
{
    Super::NativeConstruct();
    bWorldOptions=false;
    LastOpeningSize=FVector2D::ZeroVector;
    SceneWaitSeconds=TitleRevealElapsed=0.f;
    RebuildMenu();
    bRestoreSafeFocus=true;
}

bool UOGGate12NativeOpeningWidget::AcceptsOpeningButton(const UOGGate12OpeningActionButton& Button) const
{
    const auto* Player=GetOwningPlayer();
    const auto* Hud=Player?Cast<AOGWorldPresentationHud>(Player->GetHUD()):nullptr;
    if (Hud && Hud->HasPlayerHistory()) return false;
    return !bDispatching && IsInViewport() && IsVisible() && Button.Opening==this &&
        (Button.MenuGeneration==MenuGeneration || &Button==SettingsIcon.Get() || &Button==RecoveryIcon.Get());
}

void UOGGate12NativeOpeningWidget::HandleBack()
{
    if (auto* Player=GetOwningPlayer())
        if (auto* Hud=Cast<AOGWorldPresentationHud>(Player->GetHUD()); Hud && Hud->BackFromPlayerHistory()) return;
    if (Page==TEXT("confirm_clear")) DispatchNativeAction(TEXT("OG.Opening.ClearCancel"));
    else if (Page==TEXT("confirm_terminal")) DispatchNativeAction(TEXT("OG.Opening.TerminalCancel"));
    else if (bWorldOptions) DispatchNativeAction(TEXT("OG.Opening.CloseOptions"));
    else if (MenuScroll) MenuScroll->ScrollToStart();
}

FReply UOGGate12NativeOpeningWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key)
{
    if (Key.GetKey()==EKeys::Android_Back || Key.GetKey()==EKeys::Escape || Key.GetKey()==EKeys::Gamepad_FaceButton_Right)
    {
        if (!Key.IsRepeat()) HandleBack();
        return FReply::Handled();
    }
    return Super::NativeOnKeyDown(Geometry,Key);
}

void UOGGate12NativeOpeningWidget::BuildRoot()
{
    ON_SCOPE_EXIT { if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this); };

    if (!WidgetTree || WidgetTree->RootWidget) return;
    USafeZone* Safe = WidgetTree->ConstructWidget<USafeZone>(
        USafeZone::StaticClass(), TEXT("OpeningSafeArea"));
    UCanvasPanel* Canvas = WidgetTree->ConstructWidget<UCanvasPanel>(
        UCanvasPanel::StaticClass(), TEXT("OpeningNativeCanvas"));
    if (!Safe || !Canvas) return;
    // Only the artwork bleeds beneath the cutout. The title, real utility
    // controls and the complete scrollable action region use safe geometry.
    auto* Layers=WidgetTree->ConstructWidget<UOverlay>();
    WidgetTree->RootWidget=Layers;
    SafeCanvas=Canvas;
    Safe->AddChild(Canvas);

    PresentationBackdrop = WidgetTree->ConstructWidget<UOGNativePresentationBackdrop>(
        UOGNativePresentationBackdrop::StaticClass(), TEXT("OpeningPresentation"));
    PresentationBackdrop->Configure(TEXT("title"));
    auto* BackdropSlot=Layers->AddChildToOverlay(PresentationBackdrop);
    BackdropSlot->SetHorizontalAlignment(HAlign_Fill);
    BackdropSlot->SetVerticalAlignment(VAlign_Fill);
    auto* SafeSlot=Layers->AddChildToOverlay(Safe);
    SafeSlot->SetHorizontalAlignment(HAlign_Fill);
    SafeSlot->SetVerticalAlignment(VAlign_Fill);

    // Presentation content streams independently; Continue and recovery remain usable.
    UTextBlock* NativeTitle = WidgetTree->ConstructWidget<UTextBlock>(
        UTextBlock::StaticClass(), TEXT("ActualGameTitle"));
    Wordmark=NativeTitle;
    NativeTitle->SetText(NSLOCTEXT("NoWorld","TitleWordmark","NoWorld"));
    NativeTitle->SetJustification(ETextJustify::Center);
    NativeTitle->SetAutoWrapText(false);
    NativeTitle->SetColorAndOpacity(FSlateColor(OpeningTextColor));
    NativeTitle->SetFont(OpeningDisplay(45));
    NativeTitle->SetShadowOffset(FVector2D(0.f,3.f));
    NativeTitle->SetShadowColorAndOpacity(FLinearColor(0,0,0,.8f));
    auto* TitleColumn=WidgetTree->ConstructWidget<UVerticalBox>();
    TitleColumn->AddChildToVerticalBox(NativeTitle)->SetPadding(FMargin(0,0,0,4));
    Subtitle=WidgetTree->ConstructWidget<UTextBlock>();
    Subtitle->SetText(NSLOCTEXT("NoWorld","TitleSubtitle","FALSE HORIZON"));
    Subtitle->SetJustification(ETextJustify::Center);
    Subtitle->SetColorAndOpacity(FSlateColor(OrnamentGold));
    auto SubtitleFont=OpeningDisplay(20); SubtitleFont.LetterSpacing=190;
    Subtitle->SetFont(SubtitleFont);
    TitleColumn->AddChildToVerticalBox(Subtitle);
    SceneStatus=WidgetTree->ConstructWidget<UTextBlock>();
    SceneStatus->SetText(NSLOCTEXT("NoWorld","TitleScenePreparing","Preparing title scene"));
    FOGNativeUiStyle::StyleText(*SceneStatus,EOGNativeTextRole::Caption);
    SceneStatus->SetJustification(ETextJustify::Center);
    SceneStatus->SetVisibility(ESlateVisibility::Collapsed);
    TitleColumn->AddChildToVerticalBox(SceneStatus)->SetPadding(FMargin(0,14,0,3));
    SceneProgress=WidgetTree->ConstructWidget<UProgressBar>();
    SceneProgress->SetFillColorAndOpacity(OrnamentGold);
    SceneProgress->SetVisibility(ESlateVisibility::Collapsed);
    auto* SceneProgressBounds=WidgetTree->ConstructWidget<USizeBox>();
    SceneProgressBounds->SetHeightOverride(4.f);
    SceneProgressBounds->AddChild(SceneProgress);
    TitleColumn->AddChildToVerticalBox(SceneProgressBounds)->SetPadding(FMargin(36,0));
    TitleWidthConstraint = WidgetTree->ConstructWidget<USizeBox>(
        USizeBox::StaticClass(), TEXT("OpeningTitleWidthConstraint"));
    TitleWidthConstraint->SetWidthOverride(320.f);
    TitleWidthConstraint->AddChild(TitleColumn);
    TitleSlot = Canvas->AddChildToCanvas(TitleWidthConstraint);
    TitleSlot->SetAutoSize(true);
    TitleSlot->SetAnchors(FAnchors(.5f,.41f));
    TitleSlot->SetAlignment(FVector2D(.5f,.5f));

    UBorder* MenuFrame = WidgetTree->ConstructWidget<UBorder>(
        UBorder::StaticClass(), TEXT("OpeningControlsFrame"));
    MenuFrame->SetBrushColor(FLinearColor(0.f,0.f,0.f,0.f));
    MenuFrame->SetPadding(FMargin(4.f,2.f,4.f,2.f));
    Menu = WidgetTree->ConstructWidget<UVerticalBox>(
        UVerticalBox::StaticClass(), TEXT("OpeningRealButtons"));
    MenuScroll=WidgetTree->ConstructWidget<UScrollBox>();
    MenuScroll->AddChild(Menu);
    MenuFrame->AddChild(MenuScroll);
    // Constrain actual Slate desired size before Canvas auto-layout. Long
    // recovery/clear-confirmation captions otherwise push real buttons past
    // portrait edges, or off the right side of the landscape safe area.
    MenuWidthConstraint = WidgetTree->ConstructWidget<USizeBox>(
        USizeBox::StaticClass(), TEXT("OpeningViewportWidthConstraint"));
    MenuWidthConstraint->AddChild(MenuFrame);
    MenuWidthConstraint->SetWidthOverride(320.f);
    MenuWidthConstraint->SetMaxDesiredHeight(360.f);
    MenuSlot = Canvas->AddChildToCanvas(MenuWidthConstraint);
    MenuSlot->SetAutoSize(true);
    MenuSlot->SetAlignment(FVector2D(.5f,1.0f));
    MenuSlot->SetAnchors(FAnchors(.5f,.92f));
    MenuSlot->SetPosition(FVector2D(0.f,0.f));

    // Actual native utility actions, circular ornamental buttons at upper
    // right. They never replace Settings/Recovery gameplay handlers.
    AddTopUtilityIcon(Canvas,TEXT("OG.Settings.Toggle"),TEXT("⚙"),
        TEXT("Settings"),.965f,SettingsIcon);
    AddTopUtilityIcon(Canvas,TEXT("OG.Opening.Recover"),TEXT("↺"),
        TEXT("Data recovery"),.835f,RecoveryIcon);
    RebuildMenu();
}

void UOGGate12NativeOpeningWidget::AddTopUtilityIcon(
    UCanvasPanel* Canvas,FName Action,const FString& Glyph,
    const FString& Description,float RightAnchor,
    TObjectPtr<UOGGate12OpeningActionButton>& OutButton)
{
    if (!Canvas || !WidgetTree) return;
    UOGGate12OpeningActionButton* Button =
        WidgetTree->ConstructWidget<UOGGate12OpeningActionButton>(
            UOGGate12OpeningActionButton::StaticClass());
    Button->Opening=this;
    Button->SetTouchMethod(EButtonTouchMethod::PreciseTap);
    Button->Action=Action;
    Button->SetToolTipText(FText::FromString(Description));
    Button->OnClicked.AddDynamic(
        Button,&UOGGate12OpeningActionButton::InvokeOpeningAction);
    const FSlateRoundedBoxBrush Normal(
        FLinearColor(.009f,.007f,.018f,.94f),23.f,
        FLinearColor(.65f,.60f,.74f,.89f),1.2f);
    const FSlateRoundedBoxBrush Hover(
        FLinearColor(.10f,.06f,.15f,.99f),23.f,
        FLinearColor(.82f,.78f,.91f,1.f),1.6f);
    FButtonStyle Style=Button->GetStyle();
    Style.SetNormal(Normal);Style.SetHovered(Hover);
    Style.SetPressed(Hover);
    Button->SetStyle(Style);
    UTextBlock* Mark=WidgetTree->ConstructWidget<UTextBlock>(
        UTextBlock::StaticClass());
    Mark->SetText(FText::FromString(Glyph));
    Mark->SetJustification(ETextJustify::Center);
    Mark->SetColorAndOpacity(FSlateColor(OpeningTextColor));
    // Verified cmap/glyph bitmaps: the gear U+2699 lives in Symbols,
    // and recovery U+21BA lives in Math. Symbols2 misses BOTH and renders
    // fallback tofu; never repeat that rejected output.
    const bool bSettingsGlyph=Action == FName(TEXT("OG.Settings.Toggle"));
    Mark->SetFont(FSlateFontInfo(
        FPaths::ProjectContentDir() /
            (bSettingsGlyph
                ? TEXT("Slate/Fonts/NotoSansSymbols-Variable.ttf")
                : TEXT("Slate/Fonts/NotoSansMath-Regular.ttf")),30.f));
    if (UButtonSlot* IconSlot=Cast<UButtonSlot>(Button->AddChild(Mark)))
    {
        IconSlot->SetHorizontalAlignment(HAlign_Fill);
        IconSlot->SetVerticalAlignment(VAlign_Center);
        IconSlot->SetPadding(FMargin(3.f));
    }
    UCanvasPanelSlot* UtilityCanvasSlot=Canvas->AddChildToCanvas(Button);
    UtilityCanvasSlot->SetAnchors(FAnchors(.965f,.035f));
    UtilityCanvasSlot->SetPosition(FVector2D(RightAnchor<.9f?-64.f:0.f,0.f));
    UtilityCanvasSlot->SetAlignment(FVector2D(1.f,0.f));
    UtilityCanvasSlot->SetSize(FVector2D(52.f,52.f));
    OutButton=Button;
}

void UOGGate12NativeOpeningWidget::RefreshOpening(
    bool bExistingOwnedRuler, bool bHasWorldSave,
    bool bRecoverable, bool bImportAvailable,
    bool bInReducedMotion, FName CurrentPage)
{
    const bool bChanged =
        bHasRuler != bExistingOwnedRuler || bHasSave != bHasWorldSave ||
        bHasRecovery != bRecoverable || bHasImport != bImportAvailable ||
        bReducedMotion != bInReducedMotion || Page != CurrentPage;
    bHasRuler = bExistingOwnedRuler;
    bHasSave = bHasWorldSave;
    bHasRecovery = bRecoverable;
    bHasImport = bImportAvailable;
    bReducedMotion = bInReducedMotion;
    if (auto* Style=UOGReactiveUiSubsystem::Find(this)) Style->SetReducedMotion(bReducedMotion);
    if (Page!=CurrentPage) bWorldOptions=false;
    Page = CurrentPage;
    // Recovery remains available to inspect/import external backups even
    // before an account has created its first local world.
    const bool bMenuOpen=Page!=TEXT("confirm_clear") && Page!=TEXT("confirm_terminal");
    if (RecoveryIcon) RecoveryIcon->SetIsEnabled(bMenuOpen);
    if (SettingsIcon) SettingsIcon->SetIsEnabled(bMenuOpen);
    if (bChanged) RebuildMenu();
}

void UOGGate12NativeOpeningWidget::AddAction(
    const FString& Caption, FName Action, bool bEnabled, bool bPrimary)
{
    if (!WidgetTree || !Menu) return;
    UOGGate12OpeningActionButton* Button =
        WidgetTree->ConstructWidget<UOGGate12OpeningActionButton>(
            UOGGate12OpeningActionButton::StaticClass());
    if (!Button) return;
    Button->Opening = this;
    Button->SetTouchMethod(EButtonTouchMethod::PreciseTap);
    Button->Action = Action;
    Button->MenuGeneration=MenuGeneration;
    if (bEnabled && !DefaultAction) DefaultAction=Button;
    Button->SetIsEnabled(bEnabled);
    const bool bCaution=Action==TEXT("OG.Opening.Clear") || Action==TEXT("OG.Opening.ClearConfirm");
    const FLinearColor Caution(.99f,.56f,.44f,1.f);
    Button->SetBackgroundColor(FLinearColor(0.f,0.f,0.f,0.f));
    Button->OnClicked.AddDynamic(Button,
        &UOGGate12OpeningActionButton::InvokeOpeningAction);
    UTextBlock* TextLabel =
        WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
    TextLabel->SetText(FText::FromString(Caption));
    TextLabel->SetJustification(ETextJustify::Center);
    TextLabel->SetAutoWrapText(true);
    TextLabel->SetColorAndOpacity(FSlateColor(
        bEnabled ? (bCaution ? Caution : bPrimary ? OrnamentGold : OpeningTextColor) : Muted));
    TextLabel->SetFont(OpeningDisplay(bPrimary ? 34 : 19));
    if (UButtonSlot* CaptionSlot =
            Cast<UButtonSlot>(Button->AddChild(TextLabel)))
    {
        CaptionSlot->SetHorizontalAlignment(HAlign_Fill);
        CaptionSlot->SetVerticalAlignment(VAlign_Center);
        CaptionSlot->SetPadding(FMargin(12.f,4.f));
    }
    // The approved angular frame, not Slate's default grey button face.
    FOGNativeUiStyle::SkinButton(*Button);
    UOverlay* Decorations = WidgetTree->ConstructWidget<UOverlay>(
        UOverlay::StaticClass());
    UBorder* OpaqueBlack = WidgetTree->ConstructWidget<UBorder>(
        UBorder::StaticClass());
    OpaqueBlack->SetBrushColor(FLinearColor(.006f,.005f,.010f,.97f));
    UOverlaySlot* BackFill=Decorations->AddChildToOverlay(OpaqueBlack);
    BackFill->SetHorizontalAlignment(HAlign_Fill);
    BackFill->SetVerticalAlignment(VAlign_Fill);
    UOGGate12GothicChromeWidget* LiveFrame =
        WidgetTree->ConstructWidget<UOGGate12GothicChromeWidget>(
            UOGGate12GothicChromeWidget::StaticClass());
    LiveFrame->SetSurface(bPrimary?EOGNativeSurface::PrimaryAction:EOGNativeSurface::Action,false);
    LiveFrame->Configure(!bEnabled
        ? FLinearColor(.24f,.23f,.27f,1.f)
        : bCaution ? Caution : bPrimary
            ? FLinearColor(.78f,.68f,.45f,1.f)
            : FLinearColor(.56f,.54f,.61f,1.f),
        INDEX_NONE,bPrimary && bEnabled);
    UOverlaySlot* ButtonFill=Decorations->AddChildToOverlay(Button);
    ButtonFill->SetHorizontalAlignment(HAlign_Fill);
    ButtonFill->SetVerticalAlignment(VAlign_Fill);
    LiveFrame->SetVisibility(ESlateVisibility::HitTestInvisible);
    UOverlaySlot* FrameFill=Decorations->AddChildToOverlay(LiveFrame);
    FrameFill->SetHorizontalAlignment(HAlign_Fill);
    FrameFill->SetVerticalAlignment(VAlign_Fill);
    USizeBox* ControlHeight=WidgetTree->ConstructWidget<USizeBox>(
        USizeBox::StaticClass());
    ControlHeight->SetMinDesiredHeight(bPrimary ? 74.f : 52.f);
    ControlHeight->AddChild(Decorations);
    UVerticalBoxSlot* AddedButtonSlot =
        Menu->AddChildToVerticalBox(ControlHeight);
    AddedButtonSlot->SetPadding(FMargin(3.f,4.f,3.f,4.f));
}

void UOGGate12NativeOpeningWidget::RefreshContinuity(const FText& Description,bool Terminal,const FString& Feedback)
{
    if (bTerminalLife==Terminal && ContinuityDescription.EqualTo(Description) && ContinuityFeedback==Feedback) return;
    if (bTerminalLife!=Terminal) bWorldOptions=false;
    bTerminalLife=Terminal; ContinuityDescription=Description; ContinuityFeedback=Feedback; RebuildMenu();
}

void UOGGate12NativeOpeningWidget::RebuildMenu()
{
    ON_SCOPE_EXIT { if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this); };

    if (!Menu || !WidgetTree) return;
    const bool bModal=Page==TEXT("confirm_clear") || Page==TEXT("confirm_terminal");
    bRestoreSafeFocus=bRestoreSafeFocus || bModal || HasFocusedDescendants() || HasKeyboardFocus();
    ++MenuGeneration;
    DefaultAction=nullptr;
    Menu->ClearChildren();
    if (MenuScroll) MenuScroll->ScrollToStart();

    const auto AddNotice=[&](const FString& Value)
    {
        if (Value.IsEmpty()) return;
        auto* Text=WidgetTree->ConstructWidget<UTextBlock>(); Text->SetText(FText::FromString(Value));
        Text->SetAutoWrapText(true); Text->SetJustification(ETextJustify::Center);
        Text->SetFont(OpeningDisplay(22)); Text->SetColorAndOpacity(FSlateColor(OpeningTextColor));
        Menu->AddChildToVerticalBox(Text)->SetPadding(FMargin(8,9));
    };
    AddNotice(ContinuityFeedback);
    if (Page==TEXT("confirm_terminal"))
    {
        AddNotice(TEXT("Preserve this concluded World and begin another? Its Chronicle and recovery copies will remain available. The new World begins a separate life."));
        AddAction(TEXT("RETURN"),TEXT("OG.Opening.TerminalCancel"),true,true);
        AddAction(TEXT("PRESERVE AND BEGIN"),TEXT("OG.Opening.TerminalConfirm"),bTerminalLife);
        return;
    }
    if (bTerminalLife)
    {
        AddNotice(ContinuityDescription.ToString());
        AddAction(TEXT("OPEN RECORDS"),TEXT("OG.Opening.TerminalRecords"),true);
        AddAction(TEXT("BEGIN A NEW WORLD"),TEXT("OG.Opening.TerminalNew"),true,true);
        AddAction(TEXT("CONCLUDED WORLDS"),TEXT("OG.Opening.Histories"),true);
        AddAction(TEXT("BACKUPS & RECOVERY"),TEXT("OG.Opening.Recover"),true);
        return;
    }
    if (bWorldOptions && !bModal)
    {
        AddAction(TEXT("RETURN TO TITLE"),TEXT("OG.Opening.CloseOptions"),true);
        AddAction(TEXT("RECOVER EXISTING WORLD"),TEXT("OG.Opening.Recover"),true);
#if PLATFORM_ANDROID
        AddAction(bHasImport?TEXT("REVIEW IMPORTED BACKUP"):TEXT("IMPORT BACKUP"),TEXT("OG.Opening.Import"),true);
#endif
        AddAction(TEXT("CONCLUDED WORLDS"),TEXT("OG.Opening.Histories"),true);
        AddAction(TEXT("SETTINGS"),TEXT("OG.Settings.Toggle"),true);
        if (bHasRuler && bHasSave) AddAction(TEXT("CLEAR WORLD…"),TEXT("OG.Opening.Clear"),true);
        return;
    }
    if (!ContinuityDescription.IsEmpty()) AddNotice(ContinuityDescription.ToString());

    if (Page == TEXT("confirm_clear"))
    {
        UTextBlock* Notice = WidgetTree->ConstructWidget<UTextBlock>(
            UTextBlock::StaticClass(), TEXT("WorldClearWarning"));
        Notice->SetText(FText::FromString(
            TEXT("Start a new world? Your existing world is replaced only AFTER a recovery copy is preserved.")));
        Notice->SetAutoWrapText(true);
        Notice->SetJustification(ETextJustify::Center);
        Notice->SetFont(OpeningDisplay(25));
        Notice->SetColorAndOpacity(FSlateColor(OpeningTextColor));
        Menu->AddChildToVerticalBox(Notice)->SetPadding(FMargin(8.f,9.f));
        AddAction(TEXT("KEEP CURRENT WORLD"), TEXT("OG.Opening.ClearCancel"),true,true);
        AddAction(TEXT("PRESERVE COPY AND CLEAR WORLD"),
                  TEXT("OG.Opening.ClearConfirm"),bHasRuler && bHasSave && !bTerminalLife);
        return;
    }

    // Canonical opening resume requires both a stored local Ruler and an
    // existing world save; a Ruler profile alone is not a resumable world.
    const bool bWorldFilePresent = IFileManager::Get().FileExists(
        *FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("OfflineGame"),
                         TEXT("WorldState.db")));
    // A corrupt or outdated file is still user data and cannot be silently
    // discarded simply because read-only validation rejected Continue.
    if (!bWorldFilePresent && !bHasSave)
        AddNotice(TEXT("Waiting for your World to open. You can also recover an existing backup."));
    if (bWorldFilePresent && !bHasSave)
    {
        UTextBlock* Notice = WidgetTree->ConstructWidget<UTextBlock>(
            UTextBlock::StaticClass(), TEXT("UnverifiedWorldSaveNotice"));
        Notice->SetText(FText::FromString(
            TEXT("Your saved world needs recovery before you can continue.")));
        Notice->SetAutoWrapText(true);
        Notice->SetColorAndOpacity(FSlateColor(Muted));
        Notice->SetJustification(ETextJustify::Center);
        Notice->SetFont(OpeningDisplay(22));
        Menu->AddChildToVerticalBox(Notice)->SetPadding(FMargin(3.f,1.f));
    }
    // A gacha account is not a disposable single-player slot.
    // Existing worlds resume safely; new Rulers enter the established
    // Ruler flow without inventing a destructive NEW GAME option.
    if (bHasRuler && bHasSave)
        AddAction(TEXT("CONTINUE"),TEXT("OG.Opening.Continue"),true,true);
    else
        // Fresh install: enter the already-existing Ruler workflow.
        // Unverified on-disk world: fail closed until Recovery, never replace.
        AddAction(TEXT("ENTER"),TEXT("OG.Opening.Ruler"),
                  bHasSave,true);
    // Keep the entry action visually dominant. Recovery and Settings have
    // permanent top controls; their text alternatives stay in World options.
    if (!bHasSave)
        AddAction(TEXT("BACKUPS & RECOVERY"),TEXT("OG.Opening.Recover"),true);
#if PLATFORM_ANDROID
    if (bHasImport) AddAction(TEXT("REVIEW IMPORTED BACKUP"),TEXT("OG.Opening.Import"),true);
#endif
    AddAction(bHasSave?TEXT("WORLDS & BACKUPS"):TEXT("OTHER OPTIONS"),TEXT("OG.Opening.WorldOptions"),true);
}

void UOGGate12NativeOpeningWidget::DispatchNativeAction(FName Action)
{
    if (bDispatching || !IsInViewport() || !IsVisible()) return;
    if (Page==TEXT("confirm_clear") && Action!=TEXT("OG.Opening.ClearCancel") && Action!=TEXT("OG.Opening.ClearConfirm")) return;
    if (Page==TEXT("confirm_terminal") && Action!=TEXT("OG.Opening.TerminalCancel") && Action!=TEXT("OG.Opening.TerminalConfirm")) return;
    if ((Action==TEXT("OG.Opening.ClearConfirm") && Page!=TEXT("confirm_clear")) ||
        (Action==TEXT("OG.Opening.TerminalConfirm") && Page!=TEXT("confirm_terminal"))) return;
    TGuardValue<bool> Guard(bDispatching,true);
    if (Action==TEXT("OG.Opening.WorldOptions") || Action==TEXT("OG.Opening.CloseOptions"))
    {
        if (bTerminalLife) return;
        bWorldOptions=Action==TEXT("OG.Opening.WorldOptions");
        bRestoreSafeFocus=true;
        RebuildMenu();
        return;
    }
    if (Action==TEXT("OG.Opening.Clear") && !bWorldOptions) return;
    OnOpeningAction.Broadcast(Action);
}

void UOGGate12NativeOpeningWidget::NativeTick(
    const FGeometry& MyGeometry, float InDeltaTime)
{
    Super::NativeTick(MyGeometry, InDeltaTime);
    if (bRestoreSafeFocus && DefaultAction && IsInViewport())
    {
        bRestoreSafeFocus=false;
        if (auto* Player=GetOwningPlayer())
        {
            const auto* Hud=Cast<AOGWorldPresentationHud>(Player->GetHUD());
            if (!Hud || !Hud->HasPlayerHistory()) DefaultAction->SetUserFocus(Player);
        }
    }
    FVector2D Size = SafeCanvas ? SafeCanvas->GetCachedGeometry().GetLocalSize() : MyGeometry.GetLocalSize();
    if (Size.X<=0.f || Size.Y<=0.f) Size=MyGeometry.GetLocalSize();
    const bool bPortrait = Size.Y > Size.X;
    if (MenuSlot && Size.X > 0 && Size.Y > 0 && !Size.Equals(LastOpeningSize,1.f))
    {
        LastOpeningSize=Size;
        const float ColumnWidth = FMath::Min(460.f,static_cast<float>(Size.X)*(bPortrait?.88f:.42f));
        if (MenuWidthConstraint)
        {
            MenuWidthConstraint->SetWidthOverride(FMath::Clamp(ColumnWidth,1.f,FMath::Max(1.f,static_cast<float>(Size.X)-20.f)));
            // Recovery and concluded-world actions must remain reachable at every size.
            MenuWidthConstraint->SetMaxDesiredHeight(FMath::Max(1.f,bPortrait?static_cast<float>(Size.Y)*.43f:static_cast<float>(Size.Y)*.87f-65.f));
        }
        MenuSlot->SetAnchors(bPortrait ? FAnchors(.5f,.96f) : FAnchors(.76f,.91f));
        MenuSlot->SetAlignment(FVector2D(.5f,1.f));
        if (TitleSlot && TitleWidthConstraint)
        {
            const float TitleWidth=FMath::Max(1.f,static_cast<float>(Size.X)*(bPortrait?.92f:.43f));
            TitleWidthConstraint->SetWidthOverride(TitleWidth);
            TitleSlot->SetAnchors(bPortrait ? FAnchors(.5f,.41f) : FAnchors(.27f,.50f));
            if (Wordmark) Wordmark->SetFont(OpeningDisplay(FMath::Clamp(FMath::RoundToInt(TitleWidth*.14f),24,76)));
            if (Subtitle)
            {
                auto Font=OpeningDisplay(FMath::Clamp(FMath::RoundToInt(TitleWidth*.048f),12,25));
                Font.LetterSpacing=160;
                Subtitle->SetFont(Font);
            }
        }
    }
    TitleRevealElapsed=FMath::Min(1.0f,TitleRevealElapsed+FMath::Max(0.f,InDeltaTime));
    if (TitleWidthConstraint)
        TitleWidthConstraint->SetRenderOpacity(bReducedMotion?1.f:FMath::InterpEaseOut(.35f,1.f,TitleRevealElapsed,2.f));
    if (PresentationBackdrop && SceneStatus && SceneProgress)
    {
        // Optional audiovisual package loading is never a gate on saved-World entry.
        const bool bPreparing=PresentationBackdrop->GetLoadState()==EOGNativePresentationLoadState::Loading;
        SceneWaitSeconds=bPreparing?SceneWaitSeconds+FMath::Max(0.f,InDeltaTime):0.f;
        const bool bLoading=bPreparing && SceneWaitSeconds>.45f;
        SceneStatus->SetVisibility(bLoading?ESlateVisibility::HitTestInvisible:ESlateVisibility::Collapsed);
        const auto Progress=PresentationBackdrop->GetAssetLoadProgress();
        SceneProgress->SetVisibility(bLoading&&Progress.IsSet()?ESlateVisibility::HitTestInvisible:ESlateVisibility::Collapsed);
        if (bLoading&&Progress.IsSet()) SceneProgress->SetPercent(FMath::Clamp(Progress.GetValue(),0.f,1.f));
    }
}
