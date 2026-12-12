#include "UI/OGGate12NativeRulerWidget.h"
#include "Content/OGDefinitionLibrary.h"
#include "UI/OGReportPresentation.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGNativePresentationBackdrop.h"
#include "UI/OGNativeCharacterInspectionWidget.h"
#include "Misc/ScopeExit.h"

#include "Gacha/OGSharedGachaBannerDefinition.h"
#include "Narrative/OGNarrativeSessionSubsystem.h"

#include "Blueprint/WidgetTree.h"
#include "UI/OGGate12CharacterVisualCatalog.h"
#include "UI/OGGate12ExploredMapWidget.h"
#include "UI/OGGate12GothicChromeWidget.h"
#include "GameFramework/PlayerController.h"
#include "UI/OGGate12CharacterPreviewStage.h"
#include "UI/OGGate12CharacterPresentationPreferences.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "Components/Image.h"
#include "Styling/SlateBrush.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Components/Border.h"
#include "Components/ButtonSlot.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "ImageUtils.h"
#include "Misc/Paths.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/FileManager.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/SafeZone.h"
#include "Components/ScaleBox.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/UniformGridPanel.h"
#include "Components/UniformGridSlot.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "World/OGStartingRegionPresentation.h"

namespace
{
const FLinearColor TextMain(0.90f, 0.90f, 0.89f, 1.0f);
const FLinearColor TextMuted(0.55f, 0.58f, 0.61f, 1.0f);
const FLinearColor Gate12RulerGold(0.72f, 0.62f, 0.44f, 1.0f);

// A single approved-display typography hierarchy across native Ruler pages.
// The OFL Cinzel faces ship in Content/Slate/Fonts (packaged as UFS), never
// depend on Windows fonts. Keep paragraphs legible with engine-provided
// medium sans; Cinzel is reserved for headings, labels and ornamental actions.
FSlateFontInfo Gate10Type(int32 Size, bool bDisplay = false,
    bool bEmphasis = false)
{
    const FString FontFile = bDisplay
        ? FPaths::ProjectContentDir() / TEXT("Slate/Fonts/")
            / (bEmphasis ? TEXT("Cinzel-Bold.ttf") : TEXT("Cinzel-Regular.ttf"))
        : FPaths::EngineContentDir()
            / TEXT("Slate/Fonts/")
            / (bEmphasis ? TEXT("Roboto-Bold.ttf") : TEXT("Roboto-Medium.ttf"));
    return FSlateFontInfo(FontFile, static_cast<float>(Size));
}

void CenterNativeButton(UOGGate12RulerActionButton* Button, UWidget* Child)
{
    if (!Button || !Child) return;
    if (UButtonSlot* Slot = Cast<UButtonSlot>(Button->AddChild(Child)))
    {
        Slot->SetHorizontalAlignment(HAlign_Fill);
        Slot->SetVerticalAlignment(VAlign_Center);
        Slot->SetPadding(FMargin(4.f,3.f));
    }
}

struct FNativeRarityColors
{
    FLinearColor Frame;
    FLinearColor Badge;
    bool bKnown = false;
};

FNativeRarityColors ResolveRarity(FName Tier)
{
    // Frozen six-tier Gate10 palette; no fabricated/universal Absolute tier.
    // Matte outer lines only. Metallic treatment is reserved for insignia.
    if (Tier == TEXT("R"))   return { FLinearColor(.90f,.72f,.16f,1), FLinearColor(.94f,.81f,.32f,1), true };
    if (Tier == TEXT("SR"))  return { FLinearColor(.87f,.34f,.60f,1), FLinearColor(.92f,.47f,.70f,1), true };
    if (Tier == TEXT("SSR")) return { FLinearColor(.78f,.16f,.22f,1), FLinearColor(.92f,.25f,.31f,1), true };
    if (Tier == TEXT("UR"))  return { FLinearColor(.22f,.40f,.82f,1), FLinearColor(.38f,.59f,.92f,1), true };
    if (Tier == TEXT("LR"))  return { FLinearColor(.68f,.70f,.72f,1), FLinearColor(.81f,.67f,.34f,1), true };
    if (Tier == TEXT("MR"))  return { FLinearColor(.035f,.035f,.040f,1), FLinearColor(.77f,.80f,.86f,1), true };
    // Unknown and Absolute require authored source; neutral fallback only.
    return { FLinearColor(.13f,.14f,.16f,1), TextMuted, false };
}

FString DestinationTitle(EOGRulerPrimaryDestination Dest)
{
    switch (Dest)
    {
    case EOGRulerPrimaryDestination::Home: return TEXT("HOME");
    case EOGRulerPrimaryDestination::Characters: return TEXT("CHARACTERS");
    case EOGRulerPrimaryDestination::Gacha: return TEXT("GACHA");
    case EOGRulerPrimaryDestination::Territory: return TEXT("TERRITORY");
    case EOGRulerPrimaryDestination::Records: return TEXT("RECORDS");
    }
    return TEXT("UNKNOWN");
}
}

// Default Slate button brushes made black art appear as four grey tiles.
// Keep native mouse/touch, keyboard and action delegates; only omit the
// builtin filled brush so our native Gothic frames render above them.
UOGGate12RulerActionButton::UOGGate12RulerActionButton(
    const FObjectInitializer& ObjectInitializer) : Super(ObjectInitializer)
{
    FSlateBrush Empty;
    Empty.DrawAs = ESlateBrushDrawType::NoDrawType;
    WidgetStyle.SetNormal(Empty);
    WidgetStyle.SetHovered(Empty);
    WidgetStyle.SetPressed(Empty);
    WidgetStyle.SetDisabled(Empty);
}

void UOGGate12RulerActionButton::InvokeAction()
{
    if (RulerWidget) RulerWidget->InvokeAction(ActionId);
}

void UOGGate12NativeRulerWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    SetIsFocusable(true);
    BuildRoot();
}

FOGOptionalPackageHost* UOGGate12NativeRulerWidget::GetVisualPackageHost() const
{
    const auto* GI=GetGameInstance();
    const auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    return Core?Core->GetOptionalPackageHost():nullptr;
}

void UOGGate12NativeRulerWidget::NativeConstruct()
{
    Super::NativeConstruct();
    if (UOGGameCoreSubsystem* Core = GetGameInstance()
            ? GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr)
    {
        Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ResetGachaUi);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ReleaseFrozenSceneArtwork);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ReleasePreviewStage);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ResetDiplomacy);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ResetGathering);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ResetTurnFormationEditor);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ResetContentPackages);
        Core->OnCanonicalWorldEventsCommitted.RemoveAll(this);
        Core->OnCanonicalWorldEventsCommitted.AddUObject(this,&UOGGate12NativeRulerWidget::HandleGatheringEvents);
        Core->OnCanonicalWorldEventsCommitted.AddUObject(this,&UOGGate12NativeRulerWidget::HandleContentPackageReleaseEvents);
        Core->OnCanonicalRuntimeReleasing.AddUObject(
            this, &UOGGate12NativeRulerWidget::ResetCharacterDevelopment);
        Core->OnCanonicalRuntimeReleasing.AddUObject(
            this, &UOGGate12NativeRulerWidget::ResetInventoryUi);
        Core->OnCanonicalRuntimeReleasing.AddUObject(
            this, &UOGGate12NativeRulerWidget::ResetNarrativePage);
    }
    RefreshFromCanonical();
}

void UOGGate12NativeRulerWidget::NativeDestruct()
{
    SavePageScroll();
    ResetTurnFormationEditor();
    ResetGachaUi();
    ResetNarrativePage();
    ResetInventoryUi();
    ResetDiplomacy();
    ResetGathering();
    ResetCharacterDevelopment();
    ResetContentPackages();
    if (UOGGameCoreSubsystem* Core = GetGameInstance()
            ? GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr)
    {
        Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
        Core->OnCanonicalWorldEventsCommitted.RemoveAll(this);
    }
    ReleaseFrozenSceneArtwork();
    ReleasePreviewStage();
    Super::NativeDestruct();
}

void UOGGate12NativeRulerWidget::NativeTick(
    const FGeometry& MyGeometry, float InDeltaTime)
{
    Super::NativeTick(MyGeometry, InDeltaTime);
    if (bRestorePageScroll && PageScroll)
    {
        PageScroll->SetScrollOffset(PageScrollOffsets.FindRef(CurrentPageKey));
        bRestorePageScroll = false;
    }
    SynchronizeGachaUi();
    if (bGatheringOpen && bGatheringRefresh && !bGatheringBusy)
    {
        bGatheringRefresh=false;
        BuildCurrentPage();
    }
    const UGameInstance* GI = GetGameInstance();
    const UOGGate12RulerSessionSubsystem* Session =
        GI ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (ContentPackageRulerId.IsValid() && (!Session || !Session->IsBoundToStoredRuler() ||
        Session->BoundRulerId!=ContentPackageRulerId)) ResetContentPackages();
    if (bContentPackagesRefresh && !bContentPackageCommandInFlight)
    {
        bContentPackagesRefresh=false;
        const bool bRefreshPackages=Session && Session->IsBoundToStoredRuler() &&
            Session->CurrentDestination==EOGRulerPrimaryDestination::Records && RecordsSection==4;
        if (bRefreshPackages) { ClearContentPackageReview(); RefreshContentPackages(); }
    }
    if (ContentPackageRows.IsValid() && Session && Session->IsBoundToStoredRuler() &&
        Session->CurrentDestination==EOGRulerPrimaryDestination::Records && RecordsSection==4)
    {
        const float Width=ContentPackageRows->GetCachedGeometry().GetLocalSize().X;
        if (Width>200.f && FMath::Abs(Width-LastContentLibraryWidth)>8.f) RebuildContentPackageRows();
        RestoreContentPackageFocus();
    }
    const bool bInventoryContextChanged = SynchronizeInventoryContext(Session);
    const bool bNarrativeContextChanged = NarrativePageRulerId.IsValid() &&
        (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId != NarrativePageRulerId);
    if (bNarrativeContextChanged) ResetNarrativePage();
    if (SynchronizeDevelopmentContext(Session) || bInventoryContextChanged || bNarrativeContextChanged)
        BuildCurrentPage();
    if (!bTurnFormationOpen&&RosterGrid&&Content&&Session&&Session->CurrentDestination==EOGRulerPrimaryDestination::Characters&&OpenIdentityIndex==INDEX_NONE)
    {
        const float Width=Content->GetCachedGeometry().GetLocalSize().X;
        if (Width>200.f&&FMath::Abs(Width-LastRosterLayoutWidth)>4.f)
        { LastRosterLayoutWidth=Width;RebuildRosterGrid();if (auto* Style=UOGReactiveUiSubsystem::Find(this)) Style->TrackTree(this); }
    }
    const FVector2D ViewportSize = MyGeometry.GetLocalSize();
    const bool bWide = ViewportSize.X > ViewportSize.Y;
    if (HomeSceneBounds)
        HomeSceneBounds->SetHeightOverride(FMath::Max(420.f,ViewportSize.Y-(bWide?150.f:190.f)));
    if (FullPageEmptyCharactersStage)
        FullPageEmptyCharactersStage->SetHeightOverride(FMath::Max(320.f,ViewportSize.Y-230.f));
    if (bWide != bLastLayoutWide && ViewportSize.X > 0.f && ViewportSize.Y > 0.f)
    {
        bLastLayoutWide = bWide;
        BuildCurrentPage();
    }
    const bool bGachaVisible = Session && Session->IsBoundToStoredRuler() &&
        Session->CurrentDestination == EOGRulerPrimaryDestination::Gacha;
    bGachaChromeWasVisible = bGachaVisible;
    if (Gate10PortraitGachaCanvas)
        Gate10PortraitGachaCanvas->SetVisibility(bGachaVisible ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    if (Screen) Screen->SetVisibility(bGachaVisible ? ESlateVisibility::Hidden : ESlateVisibility::Visible);

}

void UOGGate12NativeRulerWidget::ShowWorldTransitionError(const FString& Error)
{
    PlayerActionContext = TEXT("world");
    LastUiError = Error;
    BuildCurrentPage();
}

void UOGGate12NativeRulerWidget::SetVisualCatalog(UOGGate12CharacterVisualCatalog* InCatalog)
{
    ReleasePreviewStage();
    VisualCatalog = InCatalog;
    RefreshFromCanonical();
}

void UOGGate12NativeRulerWidget::ReleaseRosterPreviewStages()
{
    for (const auto& Image:LeasedRosterArtwork)
        if (auto* Widget=Image.Get()) Widget->SetBrush(FSlateBrush());
    LeasedRosterArtwork.Reset();
    RosterArtworkLeases.Reset();
    for (AOGGate12CharacterPreviewStage* Stage : RosterPreviewStages)
        if (IsValid(Stage)) Stage->Destroy();
    RosterPreviewStages.Reset();
}

void UOGGate12NativeRulerWidget::ReleasePreviewStage()
{
    ReleaseRosterPreviewStages();
    if (auto* Image=LeasedDetailArtwork.Get()) Image->SetBrush(FSlateBrush());
    LeasedDetailArtwork.Reset();
    DetailArtworkLease.Reset();
    if (IsValid(PreviewStage)) PreviewStage->Destroy();
    PreviewStage = nullptr;
    LivePreviewCutoutMaterial = nullptr;
}

void UOGGate12NativeRulerWidget::BuildRoot()
{
    if (!WidgetTree || WidgetTree->RootWidget) return;

    USafeZone* Safe = WidgetTree->ConstructWidget<USafeZone>(
        USafeZone::StaticClass(), TEXT("RulerSafeArea"));
    Screen = WidgetTree->ConstructWidget<UVerticalBox>(
        UVerticalBox::StaticClass(), TEXT("RulerScreen"));
    UBorder* Background = WidgetTree->ConstructWidget<UBorder>(
        UBorder::StaticClass(), TEXT("RulerBackground"));
    if (!Safe || !Screen || !Background) return;

    WidgetTree->RootWidget = Safe;
    Safe->AddChild(Background);
    Background->SetBrushColor(FLinearColor(.003f, .003f, .005f, 1.0f));
    // Frozen Gate10's illustration is a non-interactive scene under a real
    // session-bound widget tree. No currency, art character or menu label from
    // the mock-up becomes game state or a fake hotspot.
    UOverlay* Layers = WidgetTree->ConstructWidget<UOverlay>(
        UOverlay::StaticClass(), TEXT("Gate10RulerLiveLayers"));
    Background->AddChild(Layers);
    FrozenSceneArtwork = WidgetTree->ConstructWidget<UImage>(
        UImage::StaticClass(), TEXT("Gate10RulerSceneArtOnly"));
    FrozenSceneArtwork->SetVisibility(ESlateVisibility::HitTestInvisible);
    UOverlaySlot* BackSlot = Layers->AddChildToOverlay(FrozenSceneArtwork);
    BackSlot->SetHorizontalAlignment(HAlign_Fill);
    BackSlot->SetVerticalAlignment(VAlign_Fill);
    // The imported Figma layer contains ONLY approved-layout ornaments,
    // with a transparent center and no fictional art, buttons or player data.
    UOverlaySlot* UiSlot = Layers->AddChildToOverlay(Screen);
    UiSlot->SetHorizontalAlignment(HAlign_Fill);
    UiSlot->SetVerticalAlignment(VAlign_Fill);

    // Gate10 native Gacha is anchored DIRECTLY to the live viewport.
    // Normalized Canvas slots remove the zero-desired-size ScaleBox defect.
    // No landscape Ruler fallback exists: World alone owns landscape.
    Gate10PortraitGachaCanvas = WidgetTree->ConstructWidget<UCanvasPanel>(
        UCanvasPanel::StaticClass(), TEXT("Gate10GachaTrueInteractiveCanvas"));
    Gate10PortraitGachaCanvas->SetVisibility(ESlateVisibility::Collapsed);
    UOverlaySlot* GachaSlot =
        Layers->AddChildToOverlay(Gate10PortraitGachaCanvas);
    GachaSlot->SetHorizontalAlignment(HAlign_Fill);
    GachaSlot->SetVerticalAlignment(VAlign_Fill);
    Gate10FigmaGachaChrome = WidgetTree->ConstructWidget<UImage>(
        UImage::StaticClass(), TEXT("Gate10FigmaGachaDecorOnly"));
    Gate10FigmaGachaChrome->SetVisibility(ESlateVisibility::HitTestInvisible);

    UTextBlock* Heading = WidgetTree->ConstructWidget<UTextBlock>(
        UTextBlock::StaticClass(), TEXT("GameTitle"));
    Heading->SetText(FText::FromString(TEXT("NoWorld: False Horizon")));
    Heading->SetColorAndOpacity(FSlateColor(Gate12RulerGold));
    Heading->SetJustification(ETextJustify::Center);
    Heading->SetFont(Gate10Type(28,true,true));
    UBorder* StatusBar = WidgetTree->ConstructWidget<UBorder>(
        UBorder::StaticClass(), TEXT("RulerStatusOrnamentalStrip"));
    StatusBar->SetBrushColor(FLinearColor(.010f,.010f,.013f,.94f));
    StatusBar->SetPadding(FMargin(8.f,7.f));
    StatusBar->AddChild(Heading);
    UVerticalBoxSlot* HeadingSlot = Screen->AddChildToVerticalBox(StatusBar);
    HeadingSlot->SetPadding(FMargin(7.0f, 5.0f, 7.0f, 5.0f));

    UScrollBox* Scroll = WidgetTree->ConstructWidget<UScrollBox>(
        UScrollBox::StaticClass(), TEXT("RulerScrollableContent"));
    // Keep every real roster, Records and Territory page scrollable, but
    // never expose Slate's bright platform-default scrollbar in the
    // approved dark Ruler presentation (observed as a white right rail).
    Scroll->SetScrollBarVisibility(ESlateVisibility::Collapsed);
    PageScroll = Scroll;
    UVerticalBoxSlot* ScrollSlot = Screen->AddChildToVerticalBox(Scroll);
    ScrollSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    ScrollSlot->SetPadding(FMargin(9.0f, 4.0f, 9.0f, 4.0f));
    Content = WidgetTree->ConstructWidget<UVerticalBox>(
        UVerticalBox::StaticClass(), TEXT("CanonicalPageBody"));
    Scroll->AddChild(Content);

    NavigationBar = WidgetTree->ConstructWidget<UHorizontalBox>(
        UHorizontalBox::StaticClass(), TEXT("RulerFiveDestinations"));
    UBorder* BottomFrame = WidgetTree->ConstructWidget<UBorder>(
        UBorder::StaticClass(), TEXT("Gate10BottomNavigationOrnament"));
    BottomFrame->SetBrushColor(FLinearColor(.009f,.009f,.012f,.96f));
    BottomFrame->SetPadding(FMargin(3.f,5.f));
    UOverlay* NavLayers=WidgetTree->ConstructWidget<UOverlay>(
        UOverlay::StaticClass(),TEXT("GachaDerivedFiveNativeNavLayer"));
    // The imported shared raster had an opaque WHITE backing and enlarged
    // filigree crossing all five native hitboxes. Do not draw it. Keep the
    // approved Gacha asset untouched, use separately clipped native dark
    // metal chrome for each real navigation destination below.
    UOverlaySlot* NativeButtons=NavLayers->AddChildToOverlay(NavigationBar);
    NativeButtons->SetHorizontalAlignment(HAlign_Fill);
    NativeButtons->SetVerticalAlignment(VAlign_Fill);
    BottomFrame->AddChild(NavLayers);
    USizeBox* NativeNavHeight = WidgetTree->ConstructWidget<USizeBox>(
        USizeBox::StaticClass(),TEXT("Gate10FiveNativeButtonsFullHeight"));
    NativeNavHeight->SetMinDesiredHeight(126.f);
    NativeNavHeight->AddChild(BottomFrame);
    UVerticalBoxSlot* NavSlot = Screen->AddChildToVerticalBox(NativeNavHeight);
    NavSlot->SetPadding(FMargin(5.0f, 5.0f, 5.0f, 6.0f));
}

void UOGGate12NativeRulerWidget::ReleaseFrozenSceneArtwork()
{
    if (FrozenSceneArtwork)
    {
        FrozenSceneArtwork->SetOpacity(0.f);
        FrozenSceneArtwork->SetBrush(FSlateBrush());
    }
    LoadedSceneTexture=nullptr;
    LoadedSceneSource.Reset();
    FrozenSceneArtworkLease.Reset();
}

void UOGGate12NativeRulerWidget::RefreshFrozenScene(
    EOGRulerPrimaryDestination Destination)
{
    if (!FrozenSceneArtwork) return;
    // Gate10 corrected 2026-10-17 authority: every character, location and
    // environment in the frozen mockups is illustrative and MUST be discarded.
    // Never import cropped or retouched mockup screenshots as game art.
    ReleaseFrozenSceneArtwork();


    if (Destination != EOGRulerPrimaryDestination::Home || !VisualCatalog)
        return;

    const UGameInstance* GI = GetGameInstance();
    const UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Session || !Session->IsBoundToStoredRuler())
        return;

    // Use only exact source/Registry bindings for an actually OWNED unit.
    // Empty worlds intentionally retain the invariant black background.
    for (const FOGRosterIdentityViewModel& Identity : Session->OwnedRoster)
    {
        const FOGRosterManifestationViewModel* Owned =
            Identity.Manifestations.FindByPredicate(
                [&Identity](const FOGRosterManifestationViewModel& Candidate)
                {
                    return Candidate.ManifestationId ==
                        Identity.SelectedManifestationId;
                });
        if (!Owned || !Owned->ManifestationId.IsValid())
            continue;

        const FOGGate12CharacterVisualEntry* Approved =
            VisualCatalog->FindExact(Identity.IdentityId, Owned->ActiveVersionId,GetVisualPackageHost());
        if (!Approved)
            continue;

        FOGPlayerProfileSettings Profile;
        FString ProfileError;
        if (!FOGPlayerProfileSettingsService::Load(
                FOGPlayerProfileSettingsService::DefaultProfilePath(),
                Profile, ProfileError))
        {
            // Fail closed: unknown privacy profile never exposes adult art.
            Profile.bSfwPresentation = true;
        }
        const auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        TUniquePtr<FOGDefinitionConsumerLease> Lease;
        auto* Texture=UOGGate12CharacterVisualCatalog::LoadExactArtwork(*Approved,Identity.IdentityId,
            Owned->ActiveVersionId,Profile.bSfwPresentation,Core?Core->GetOptionalPackageHost():nullptr,Lease);
        if (!Texture) continue;
        if (Lease) FrozenSceneArtworkLease=MakeShareable(Lease.Release());

        // Art is purely visual and non-interactive; the approved 5-destination
        // native UMG navigation and canonical state remain authoritative.
        FrozenSceneArtwork->SetBrushFromTexture(Texture, true);
        FrozenSceneArtwork->SetOpacity(.75f);
        return;
    }
}

void UOGGate12NativeRulerWidget::AddMessage(
    UVerticalBox* Parent, const FString& Value, int32 FontSize, FLinearColor Tint)
{
    if (!Parent || !WidgetTree) return;
    UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
    Label->SetText(FText::FromString(Value));
    Label->SetColorAndOpacity(FSlateColor(Tint));
    Label->SetAutoWrapText(true);
    const bool bChapter = FontSize >= 20 ||
        Value == TEXT("KNOWN EXPLORATION") ||
        Value == TEXT("MY TERRITORIES") ||
        Value == TEXT("ANALYTICAL OVERLAY");
    const int32 ReadableSize = FontSize < 20
        ? FMath::Max(23, FMath::RoundToInt(FontSize*1.42f))
        : FMath::Max(28, FMath::RoundToInt(FontSize*1.20f));
    Label->SetFont(Gate10Type(ReadableSize,bChapter,bChapter));
    // Empty-state messages belong in the centered Gothic page composition.
    // Longer live report text and metadata remain left-aligned for scanning.
    const bool bEmptyState = Value.StartsWith(TEXT("No ")) ||
        Value.StartsWith(TEXT("NO ")) ||
        Value.StartsWith(TEXT("0 "));
    Label->SetJustification(bChapter || bEmptyState
        ? ETextJustify::Center : ETextJustify::Left);
    UVerticalBoxSlot* LayoutSlot = Parent->AddChildToVerticalBox(Label);
    LayoutSlot->SetHorizontalAlignment(HAlign_Fill);
    LayoutSlot->SetPadding(FMargin(10.f,8.f));
}

void UOGGate12NativeRulerWidget::AddAction(
    UVerticalBox* Parent, const FString& Title, const FString& Action, bool bEnabled)
{
    if (!Parent || !WidgetTree) return;
    UOGGate12RulerActionButton* Button =
        WidgetTree->ConstructWidget<UOGGate12RulerActionButton>(
            UOGGate12RulerActionButton::StaticClass());
    Button->RulerWidget = this;
    Button->ActionId = Action;
    Button->SetIsEnabled(bEnabled);
    Button->SetBackgroundColor(FLinearColor(0.f,0.f,0.f,0.f));
    Button->OnClicked.AddDynamic(Button, &UOGGate12RulerActionButton::InvokeAction);
    UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass());
    Label->SetText(FText::FromString(Title));
    Label->SetColorAndOpacity(FSlateColor(bEnabled ? TextMain : TextMuted));
    Label->SetJustification(ETextJustify::Center);
    Label->SetFont(Gate10Type(23,false,true));
    CenterNativeButton(Button,Label);
    FOGNativeUiStyle::SkinButton(*Button);
    auto* Layers=FOGNativeUiStyle::Surface(*WidgetTree,Button,EOGNativeSurface::Action);
    USizeBox* TouchHeight=WidgetTree->ConstructWidget<USizeBox>(
        USizeBox::StaticClass());
    TouchHeight->SetMinDesiredHeight(62.f);
    TouchHeight->AddChild(Layers);
    UVerticalBoxSlot* LayoutSlot =
        Parent->AddChildToVerticalBox(TouchHeight);
    LayoutSlot->SetPadding(FMargin(3.f,2.f,3.f,2.f));
}

void UOGGate12NativeRulerWidget::BuildNav()
{
    if (!NavigationBar || !WidgetTree) return;
    NavigationBar->ClearChildren();
    // Approved Gate10 five-column bottom nav: tall insignia, fine top/bottom
    // rails, actual clickable destinations, invariant black base. Sample
    // accents in the mockup are NOT a universal hard-coded violet theme.
    static const TCHAR* Titles[5] =
    {
        TEXT("HOME"), TEXT("CHARACTERS"), TEXT("GACHA"),
        TEXT("TERRITORY"), TEXT("RECORDS")
    };
    static const TCHAR* Marks[5] =
    {
        TEXT("âœ§"), TEXT("â—‡"), TEXT("âœ¦"), TEXT("â™œ"), TEXT("â–¤")
    };
    const UGameInstance* GI = GetGameInstance();
    const UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    // Contextual UI metal/insignia tint comes only from an actually selected
    // and owned Manifestation's canonical rarity. Unknown/default is neutral,
    // never a fabricated player's power, world, location or progression.
    FLinearColor ContextAccent(.70f,.69f,.74f,1.f);
    if (Session && Session->SelectedManifestationId.IsValid())
    {
        for (const FOGRosterIdentityViewModel& Identity : Session->OwnedRoster)
        {
            const FOGRosterManifestationViewModel* Selected =
                Identity.Manifestations.FindByPredicate(
                    [Session](const FOGRosterManifestationViewModel& M)
                    {
                        return M.ManifestationId == Session->SelectedManifestationId;
                    });
            if (Selected)
            {
                const FNativeRarityColors Rarity =
                    ResolveRarity(Selected->CurrentRarity);
                if (Rarity.bKnown) ContextAccent = Rarity.Frame;
                break;
            }
        }
    }
    for (int32 Index = 0; Index < 5; ++Index)
    {
        UOGGate12RulerActionButton* Button =
            WidgetTree->ConstructWidget<UOGGate12RulerActionButton>(
                UOGGate12RulerActionButton::StaticClass());
        const bool bSelected = Session &&
            static_cast<int32>(Session->CurrentDestination) == Index;
        Button->RulerWidget = this;
        Button->ActionId = FString::Printf(TEXT("nav/%d"), Index);
        Button->SetBackgroundColor(FLinearColor(0.f,0.f,0.f,0.f));
        Button->OnClicked.AddDynamic(
            Button, &UOGGate12RulerActionButton::InvokeAction);
        UVerticalBox* NativeInsignia =
            WidgetTree->ConstructWidget<UVerticalBox>(
                UVerticalBox::StaticClass());
        UBorder* TopRule = WidgetTree->ConstructWidget<UBorder>(
            UBorder::StaticClass());
        TopRule->SetBrushColor(bSelected
            ? ContextAccent : FLinearColor(.27f,.26f,.31f,1.f));
        USizeBox* ThinTopRule = WidgetTree->ConstructWidget<USizeBox>(
            USizeBox::StaticClass());
        ThinTopRule->SetHeightOverride(1.f);
        ThinTopRule->AddChild(TopRule);
        NativeInsignia->AddChildToVerticalBox(ThinTopRule);
        UTextBlock* Icon = WidgetTree->ConstructWidget<UTextBlock>(
            UTextBlock::StaticClass());
        // Native Slate filigree paints the selected insignia beneath this
        // reserved accessibility-safe vertical glyph space.
        Icon->SetText(FText::FromString(TEXT(" ")));
        Icon->SetJustification(ETextJustify::Center);
        Icon->SetColorAndOpacity(FSlateColor(bSelected
            ? ContextAccent : FLinearColor(.57f,.55f,.61f,1.f)));
        FSlateFontInfo IconFont = Icon->GetFont();
        IconFont.Size = 31;
        Icon->SetFont(IconFont);
        NativeInsignia->AddChildToVerticalBox(Icon)
            ->SetPadding(FMargin(0.f,5.f,0.f,0.f));
        UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>(
            UTextBlock::StaticClass());
        Label->SetText(FText::FromString(Titles[Index]));
        Label->SetJustification(ETextJustify::Center);
        Label->SetColorAndOpacity(FSlateColor(bSelected
            ? FLinearColor(.91f,.90f,.92f,1.f)
            : FLinearColor(.65f,.63f,.68f,1.f)));
        // Long destination captions must stay inside their actual fifth
        // of the screen; preserve readable point size without clipping.
        // 360px wide S26-like portrait fixture gives only ~70px per
        // destination: preserve all five full labels without text crossing
        // native metal cell borders. The icon supplies visual emphasis.
        const int32 CaptionSize =
            (Index==1 || Index==3) ? 14 : 18;
        Label->SetFont(Gate10Type(CaptionSize,true,true));
        Label->SetAutoWrapText(false);
        Label->SetMinDesiredWidth(0.f);
        UVerticalBoxSlot* InsigniaTitle =
            NativeInsignia->AddChildToVerticalBox(Label);
        InsigniaTitle->SetPadding(FMargin(0.f,2.f,0.f,8.f));
        InsigniaTitle->SetHorizontalAlignment(HAlign_Fill);
        CenterNativeButton(Button,NativeInsignia);
        UOverlay* Layers = WidgetTree->ConstructWidget<UOverlay>(
            UOverlay::StaticClass());
        UOGGate12GothicChromeWidget* Gothic =
            WidgetTree->ConstructWidget<UOGGate12GothicChromeWidget>(
                UOGGate12GothicChromeWidget::StaticClass());
        Gothic->Configure(bSelected ? ContextAccent
            : FLinearColor(.49f,.46f,.54f,1.f),Index,bSelected);
        UOverlaySlot* RealNavHit=Layers->AddChildToOverlay(Button);
        RealNavHit->SetHorizontalAlignment(HAlign_Fill);
        RealNavHit->SetVerticalAlignment(VAlign_Fill);
        Gothic->SetVisibility(ESlateVisibility::HitTestInvisible);
        UOverlaySlot* BoundedNavChrome=Layers->AddChildToOverlay(Gothic);
        BoundedNavChrome->SetHorizontalAlignment(HAlign_Fill);
        BoundedNavChrome->SetVerticalAlignment(VAlign_Fill);
        UHorizontalBoxSlot* NavigationCell =
            NavigationBar->AddChildToHorizontalBox(Layers);
        NavigationCell->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        NavigationCell->SetPadding(FMargin(1.f,0.f));
    }
}

void UOGGate12NativeRulerWidget::RefreshFromCanonical()
{
    CharacterSectionManifestation=FOGEntityId();
    ComparedManifestation=FOGEntityId();
    CharacterHistoryBefore=CharacterHistoryNext=FOGWorldEventCursor();
    CharacterHistoryBack.Reset();
    // An explicit refresh may follow recovery of a world with the same IDs.
    // Require a fresh review rather than keeping a previous world's quote.
    ResetCharacterDevelopment();
    ClearGachaReview();
    ClearInventoryReview();
    ClearNarrativeReview();
    ClearContentPackageReview();
    ClearTerritoryProjectReview();
    if (!Screen) BuildRoot();
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;

    if (Session)
    {
        FString Error;
        if (!Session->IsBoundToStoredRuler())
        {
            // Recovery/import can replace the canonical runtime after this
            // widget is constructed. Attempt a READ-ONLY restore.
            Session->TryRestoreLocalRuler(Error);
        }
        if (Session->IsBoundToStoredRuler())
        {
            if (!Session->RefreshCanonicalProjections(Error))
                LastUiError = Error;
            else LastUiError.Reset();
        }
        else if (!Error.IsEmpty())
        {
            LastUiError = Error;
        }
    }
    BuildCurrentPage();
}

void UOGGate12NativeRulerWidget::BuildCurrentPage()
{
    ON_SCOPE_EXIT { if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this); };

    ReleaseTurnFormationArtwork();
    if (!Content) return;
    SavePageScroll();
    if (HomeScene) HomeScene->SetPresentationActive(false);
    HomeScene = nullptr;
    HomeSceneBounds = nullptr;
    ManifestationLabelEditor = nullptr;
    ManagementIdentity = FOGContentId();
    ManagementManifestation = FOGEntityId();
    CharacterSkillRows = nullptr;
    CharacterSkillSummary = nullptr;
    ContentPackageRows.Reset();
    ContentPackageSummary.Reset();
    RosterGrid = nullptr;
    TerritoryMapWidget = nullptr;
    FullPageEmptyCharactersStage = nullptr;
    LastCharactersViewportHeight = 0.f;
    Content->ClearChildren();
    if (OpenIdentityIndex == INDEX_NONE || !bPrefer3DCharacterPresentation)
        ReleasePreviewStage();
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (Session && OpenIdentityStableId.IsValid())
    {
        OpenIdentityIndex = Session->OwnedRoster.IndexOfByPredicate([&](const auto& I){return I.IdentityId==OpenIdentityStableId;});
        if (OpenIdentityIndex==INDEX_NONE) OpenIdentityStableId=FOGContentId();
    }
    CurrentPageKey = NavigationKey();
    bRestorePageScroll = true;
    SynchronizeDevelopmentContext(Session);
    SynchronizeInventoryContext(Session);
    if (!Session || !Session->IsBoundToStoredRuler() ||
        Session->CurrentDestination != EOGRulerPrimaryDestination::Territory)
    {
        ResetTerritoryProjectOrders();
        ResetDiplomacy();
        ResetGathering();
    }
    RefreshFrozenScene(Session ? Session->CurrentDestination
                              : EOGRulerPrimaryDestination::Home);

    if (!Session || !Session->IsBoundToStoredRuler())
    {
        AddMessage(Content, TEXT("YOUR WORLD AWAITS"), 25, Gate12RulerGold);
        AddMessage(Content,
            TEXT("Continue your existing journey or create your Ruler to begin."),
            18, TextMuted);
        AddAction(Content, TEXT("CONTINUE YOUR JOURNEY"), TEXT("restore-ruler"));
        AddAction(Content, TEXT("CREATE YOUR RULER"), TEXT("create-ruler"));
        BuildNav();
        return;
    }

    // Common Gate10 gothic chapter heading on all five actual Ruler pages.
    // Same black/silver angular chrome as the approved Gacha screen;
    // destination symbols are neutral UI navigation, not invented lore.
    UOverlay* HeadingLayers=WidgetTree->ConstructWidget<UOverlay>(
        UOverlay::StaticClass(), TEXT("Gate10SharedRulerChapterHeader"));
    UOGGate12GothicChromeWidget* HeadingFrame=
        WidgetTree->ConstructWidget<UOGGate12GothicChromeWidget>(
            UOGGate12GothicChromeWidget::StaticClass());
    HeadingFrame->Configure(FLinearColor(.65f,.59f,.75f,1.f),
        INDEX_NONE,true);
    HeadingFrame->SetSurface(EOGNativeSurface::Panel,false);
    HeadingLayers->AddChildToOverlay(HeadingFrame);
    UTextBlock* HeadingText=WidgetTree->ConstructWidget<UTextBlock>(
        UTextBlock::StaticClass(),TEXT("CanonicalDestinationChapterTitle"));
    HeadingText->SetText(FText::FromString(
        DestinationTitle(Session->CurrentDestination)));
    HeadingText->SetJustification(ETextJustify::Center);
    HeadingText->SetColorAndOpacity(FSlateColor(
        FLinearColor(.88f,.83f,.95f,1.f)));
    HeadingText->SetFont(Gate10Type(34,true,true));
    UOverlaySlot* HeadingTextSlot=HeadingLayers->AddChildToOverlay(HeadingText);
    HeadingTextSlot->SetHorizontalAlignment(HAlign_Fill);
    HeadingTextSlot->SetVerticalAlignment(VAlign_Center);
    USizeBox* HeadingHeight=WidgetTree->ConstructWidget<USizeBox>(
        USizeBox::StaticClass());
    HeadingHeight->SetMinDesiredHeight(112.f);
    HeadingHeight->AddChild(HeadingLayers);
    if (Session->CurrentDestination != EOGRulerPrimaryDestination::Home)
        Content->AddChildToVerticalBox(HeadingHeight)
            ->SetPadding(FMargin(4.f,0.f,4.f,8.f));
    if (!LastUiError.IsEmpty()) AddMessage(Content, FOGNativeUiStyle::ActionFailure(PlayerActionContext,LastUiError).ToString(), 16, TextMuted);
    if (bInventoryOpen)
    {
        BuildInventory();
        BuildNav();
        return;
    }
    switch (Session->CurrentDestination)
    {
    case EOGRulerPrimaryDestination::Home:
        BuildHome();
        break;
    case EOGRulerPrimaryDestination::Characters:
        if (bTurnFormationOpen) BuildTurnFormationEditor(*Session);
        else if (OpenIdentityIndex == INDEX_NONE) BuildRoster();
        else BuildCharacterDetail();
        break;
    case EOGRulerPrimaryDestination::Gacha:
        BuildGacha();
        break;
    case EOGRulerPrimaryDestination::Territory:
        BuildTerritory();
        break;
    case EOGRulerPrimaryDestination::Records:
        BuildRecords();
        break;
    }
    BuildNav();
}


void UOGGate12NativeRulerWidget::BuildHome()
{
    if (!Content || !WidgetTree) return;
    const UGameInstance* GI = GetGameInstance();
    const UOGGate12RulerSessionSubsystem* Session =
        GI ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Session || !Session->IsBoundToStoredRuler()) return;

    // One native viewport-anchored Home stage, using the accepted Gacha
    // screen's permanent obsidian, silver borders and restrained typography.
    // A full-height grey placeholder and a second nav rail are prohibited.
    USizeBox* Bounds=WidgetTree->ConstructWidget<USizeBox>(
        USizeBox::StaticClass(),TEXT("Gate10HomeOneSceneNotThreeColumns"));
    HomeSceneBounds = Bounds;
    Bounds->SetMinDesiredWidth(240.f);
    // The 505-unit stage rendered only 216 physical pixels on the real
    // portrait fixture. Reserve the actual available tall viewport rather
    // than reproducing a short banner inside an otherwise empty Ruler page.
    Bounds->SetHeightOverride(FMath::Max(420.f, GetCachedGeometry().GetLocalSize().Y-190.f));
    UCanvasPanel* Scene=WidgetTree->ConstructWidget<UCanvasPanel>(
        UCanvasPanel::StaticClass(),TEXT("Gate10HomeAnchoredPortraitScene"));
    Bounds->AddChild(Scene);
    Content->AddChildToVerticalBox(Bounds)->SetPadding(FMargin(2.f,3.f,2.f,4.f));

    auto Position=[Scene](UWidget* Widget,float X,float Y,
        float X2,float Y2)
    {
        UCanvasPanelSlot* Slot=Scene->AddChildToCanvas(Widget);
        Slot->SetAnchors(FAnchors(X,Y,X2,Y2));
        Slot->SetOffsets(FMargin(0.f));
    };
    UBorder* Void=WidgetTree->ConstructWidget<UBorder>(
        UBorder::StaticClass(),TEXT("Gate10HomeObsidianVoid"));
    // Owned source-backed character art can remain visible behind Home.
    // Do not manufacture a portrait for an empty Registry roster.
    Void->SetBrushColor(FLinearColor(.003f,.003f,.007f,
        Session->OwnedRoster.IsEmpty() ? .92f : .17f));
    Position(Void,0.f,0.f,1.f,1.f);
    UOGGate12GothicChromeWidget* HomeRails =
        WidgetTree->ConstructWidget<UOGGate12GothicChromeWidget>(
            UOGGate12GothicChromeWidget::StaticClass(),
            TEXT("Gate10HomeSharedGachaOrnamentalRails"));
    HomeRails->Configure(FLinearColor(.58f,.56f,.63f,1.f),
        INDEX_NONE,false);
    HomeRails->SetVisibility(ESlateVisibility::HitTestInvisible);
    Position(HomeRails,.016f,.011f,.983f,.994f);

    HomeScene = WidgetTree->ConstructWidget<UOGNativePresentationBackdrop>(
        UOGNativePresentationBackdrop::StaticClass(), TEXT("LivingLobbyPresentation"));
    HomeScene->Configure(TEXT("lobby"));
    // Scenery is installed independently from the currently selected character.
    Position(HomeScene,0.f,0.f,1.f,1.f);

    auto TextAt=[this,&Position](const FString& String,
        const TCHAR* Key,float X,float Y,float X2,float Y2,
        int32 Size,const FLinearColor& Ink)
    {
        UTextBlock* Text=WidgetTree->ConstructWidget<UTextBlock>(
            UTextBlock::StaticClass(),FName(Key));
        Text->SetText(FText::FromString(String));
        Text->SetJustification(ETextJustify::Center);
        Text->SetAutoWrapText(true);
        Text->SetColorAndOpacity(FSlateColor(Ink));
        Text->SetFont(Gate10Type(Size,
            Size>=22, Size>=40));
        Position(Text,X,Y,X2,Y2);
    };
    const FLinearColor Silver(.84f,.81f,.90f,1.f);
    const FLinearColor Dim(.56f,.53f,.64f,1.f);
    // Ruler is the canonical account/world actor, NOT a Character
    // Manifestation. Never show opaque persistence IDs or promote empty
    // ownership records to the Home screen.
    TextAt(TEXT("NoWorld"),TEXT("Gate10HomeActualModeTitle"),
        .075f,.045f,.92f,.13f,45,Silver);
    const auto* LobbyIdentity = Session->OwnedRoster.FindByPredicate([&](const auto& I)
        { return I.Manifestations.ContainsByPredicate([&](const auto& M){return M.ManifestationId==Session->SelectedManifestationId;}); });
    if (LobbyIdentity)
    {
        TMap<FString,bool> Preferences; FString PreferenceError;
        FOGGate12CharacterPresentationPreferences::LoadAll(FOGPlayerProfileSettingsService::DefaultProfilePath(),Preferences,PreferenceError);
        const bool ThreeDimensional=Preferences.FindRef(FOGGate12CharacterPresentationPreferences::MakeKey(
            Session->BoundRulerId,LobbyIdentity->IdentityId,Session->SelectedManifestationId));
        auto* Character=WidgetTree->ConstructWidget<UVerticalBox>();
        AddCharacterVisual(Character,*LobbyIdentity,ThreeDimensional);
        auto* CharacterFit=WidgetTree->ConstructWidget<UScaleBox>();
        CharacterFit->SetStretch(EStretch::ScaleToFit);
        CharacterFit->AddChild(Character);
        Position(CharacterFit,.08f,.13f,.92f,.65f);
        if (!LobbyIdentity->DisplayNameKey.IsEmpty())
            TextAt(LobbyIdentity->DisplayNameKey,TEXT("LobbySelectedCharacter"),.12f,.60f,.88f,.66f,27,Silver);
    }

    auto NativeAction=[this,&Position](const TCHAR* Caption,
        const TCHAR* Action,float Y)
    {
        UOverlay* Surface=WidgetTree->ConstructWidget<UOverlay>(
            UOverlay::StaticClass());
        UBorder* Back=WidgetTree->ConstructWidget<UBorder>(
            UBorder::StaticClass());
        Back->SetBrushColor(FLinearColor(.014f,.010f,.026f,.96f));
        UOverlaySlot* BackFill=Surface->AddChildToOverlay(Back);
        BackFill->SetHorizontalAlignment(HAlign_Fill);
        BackFill->SetVerticalAlignment(VAlign_Fill);
        UOGGate12GothicChromeWidget* Frame=
            WidgetTree->ConstructWidget<UOGGate12GothicChromeWidget>(
                UOGGate12GothicChromeWidget::StaticClass());
        Frame->Configure(FLinearColor(.74f,.65f,.83f,1.f),
            INDEX_NONE,false);
        Frame->SetVisibility(ESlateVisibility::HitTestInvisible);
        UOverlaySlot* FrameFill=Surface->AddChildToOverlay(Frame);
        FrameFill->SetHorizontalAlignment(HAlign_Fill);
        FrameFill->SetVerticalAlignment(VAlign_Fill);
        UOGGate12RulerActionButton* Button=
            WidgetTree->ConstructWidget<UOGGate12RulerActionButton>(
                UOGGate12RulerActionButton::StaticClass());
        Button->RulerWidget=this;
        Button->ActionId=Action;
        Button->SetBackgroundColor(FLinearColor(0.f,0.f,0.f,0.f));
        Button->OnClicked.AddDynamic(
            Button,&UOGGate12RulerActionButton::InvokeAction);
        UTextBlock* Label=WidgetTree->ConstructWidget<UTextBlock>(
            UTextBlock::StaticClass());
        Label->SetText(FText::FromString(Caption));
        Label->SetJustification(ETextJustify::Center);
        // The three Figma chrome actions are narrow. Center compact,
        // single-line text inside each full-surface native hit target.
        Label->SetAutoWrapText(false);
        Label->SetColorAndOpacity(FSlateColor(
            FLinearColor(.87f,.84f,.93f,1.f)));
        // Captured 26 pt ENTER WORLD clipped left by 4 pixels; 24 pt
        // stays readable and remains entirely within the approved rail.
        Label->SetFont(Gate10Type(24,true,true));
        CenterNativeButton(Button,Label);
        UOverlaySlot* ButtonFill=Surface->AddChildToOverlay(Button);
        ButtonFill->SetHorizontalAlignment(HAlign_Fill);
        ButtonFill->SetVerticalAlignment(VAlign_Fill);
        Position(Surface,.17f,Y,.83f,Y+.095f);
    };
    // World is the only Home CTA. Characters/Gacha remain in the permanent
    // five-way nav; duplicate destinations are removed, not merely hidden.
    const auto* Hud = GetOwningPlayer() ? Cast<AOGWorldPresentationHud>(GetOwningPlayer()->GetHUD()) : nullptr;
    const bool bCanResume = Hud && Hud->HasRetainedOwnedEncounter();
    NativeAction(bCanResume ? TEXT("RESUME ENCOUNTER") : TEXT("ENTER WORLD"), TEXT("world"), .69f);
    NativeAction(TEXT("INVENTORY & EQUIPMENT"),TEXT("inventory/open"),.80f);

    UBorder* Rule=WidgetTree->ConstructWidget<UBorder>(
        UBorder::StaticClass());
    Rule->SetBrushColor(FLinearColor(.38f,.34f,.46f,.74f));
    Position(Rule,.06f,.917f,.94f,.919f);
    TextAt(FString::Printf(TEXT("%d TERRITORIES"),
        Session->TerritoryProjection.Territories.Num()),
        TEXT("HomeRealTerritoryCount"),.055f,.933f,.46f,.975f,18,Dim);
    TextAt(FString::Printf(TEXT("%d UNREAD REPORTS"),
        Session->HomeProjection.UnacknowledgedReportCount),
        TEXT("HomeActualReportCount"),.52f,.933f,.96f,.975f,18,Dim);
}

void UOGGate12NativeRulerWidget::HandleRosterSearchChanged(
    const FText& NewText)
{
    RosterSearchQuery = NewText.ToString();
    RebuildRosterGrid();
}

void UOGGate12NativeRulerWidget::BuildRoster()
{
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    // The protagonist is always available independently of gacha ownership.
    // This is NOT a character Manifestation and is never counted as one.
    if (Session && Session->IsBoundToStoredRuler())
    {
        AddMessage(Content, TEXT("YOUR RULER"), 22, TextMain);
        AddAction(Content, TEXT("CONTROL THE RULER"), TEXT("select-ruler"));
        AddAction(Content, TEXT("TURN FORMATIONS"), TEXT("formation/open"));
        AddAction(Content, TEXT("INTERACTIONS"), TEXT("interaction/open"));
    }
    if (!Session || Session->OwnedRoster.IsEmpty())
    {
        // No invented portrait, no stand-alone rotating QA tab in the
        // production roster. The per-owned-Manifestation 2D/3D switch is
        // already implemented in BuildCharacterDetail().
        USizeBox* EmptyStage=WidgetTree->ConstructWidget<USizeBox>(
            USizeBox::StaticClass(),TEXT("CanonicalEmptyOwnedRosterStage"));
        // Characters is its OWN full-viewport destination, not a 620-unit
        // inset inside Home. The viewport is ~1250 Slate layout units on
        // our 432x700 portrait fixture (DPI ~0.5). Fill it completely.
        EmptyStage->SetMinDesiredHeight(1130.f);
        FullPageEmptyCharactersStage=EmptyStage;
        UOverlay* EmptyLayers=WidgetTree->ConstructWidget<UOverlay>(
            UOverlay::StaticClass(),TEXT("CharacterEmptyFullscreenLayers"));
        UBorder* Black=WidgetTree->ConstructWidget<UBorder>(
            UBorder::StaticClass());
        Black->SetBrushColor(FLinearColor(.004f,.003f,.009f,1.f));
        UOverlaySlot* BlackFill=EmptyLayers->AddChildToOverlay(Black);
        BlackFill->SetHorizontalAlignment(HAlign_Fill);
        BlackFill->SetVerticalAlignment(VAlign_Fill);
        auto* Atmosphere=WidgetTree->ConstructWidget<UOGNativePresentationBackdrop>();
        Atmosphere->Configure(TEXT("roster"));
        auto* AtmosphereSlot=EmptyLayers->AddChildToOverlay(Atmosphere);
        AtmosphereSlot->SetHorizontalAlignment(HAlign_Fill);
        AtmosphereSlot->SetVerticalAlignment(VAlign_Fill);
        UOGGate12GothicChromeWidget* Frame=
            WidgetTree->ConstructWidget<UOGGate12GothicChromeWidget>(
                UOGGate12GothicChromeWidget::StaticClass());
        Frame->Configure(FLinearColor(.48f,.43f,.57f,.72f),INDEX_NONE,false);
        Frame->SetVisibility(ESlateVisibility::HitTestInvisible);
        UOverlaySlot* FrameSlot=EmptyLayers->AddChildToOverlay(Frame);
        FrameSlot->SetHorizontalAlignment(HAlign_Fill);
        FrameSlot->SetVerticalAlignment(VAlign_Fill);
        UVerticalBox* Copy=WidgetTree->ConstructWidget<UVerticalBox>(
            UVerticalBox::StaticClass());
        AddMessage(Copy,TEXT("NO OWNED CHARACTERS"),31,TextMain);
        AddMessage(Copy,
            TEXT("Acquired characters appear here."),
            18,TextMuted);
        UOverlaySlot* CopySlot=EmptyLayers->AddChildToOverlay(Copy);
        CopySlot->SetHorizontalAlignment(HAlign_Fill);
        CopySlot->SetVerticalAlignment(VAlign_Center);
        EmptyStage->AddChild(EmptyLayers);
        UVerticalBoxSlot* FullPage=Content->AddChildToVerticalBox(EmptyStage);
        FullPage->SetHorizontalAlignment(HAlign_Fill);
        FullPage->SetPadding(FMargin(1.f,2.f,1.f,4.f));
#if !UE_BUILD_SHIPPING
        // The automated noncanonical source integrity fixture still needs
        // its direct qa/open entry point. It is intentionally NOT a visible
        // roster action or a fictional owned Character card.
        if (bDevelopmentQaViewerOpen)
            BuildDevelopmentQaCharacterViewer();
#endif
        return;
    }
    UEditableTextBox* Search = WidgetTree->ConstructWidget<UEditableTextBox>(
        UEditableTextBox::StaticClass());
    Search->SetHintText(FText::FromString(TEXT("Search owned characters")));
    Search->SetText(FText::FromString(RosterSearchQuery));
    Search->OnTextChanged.AddDynamic(
        this, &UOGGate12NativeRulerWidget::HandleRosterSearchChanged);
    FOGNativeUiStyle::StyleSearch(*Search);
    Content->AddChildToVerticalBox(Search);
    BuildRosterControls();

    RosterGrid = WidgetTree->ConstructWidget<UUniformGridPanel>(
        UUniformGridPanel::StaticClass());
    RosterGrid->SetSlotPadding(FMargin(5.f,7.f));
    UScaleBox* Responsive = WidgetTree->ConstructWidget<UScaleBox>(
        UScaleBox::StaticClass());
    Responsive->SetStretch(EStretch::ScaleToFit);
    Responsive->SetStretchDirection(EStretchDirection::DownOnly);
    Responsive->AddChild(RosterGrid);
    Content->AddChildToVerticalBox(Responsive);
    RebuildRosterGrid();
}

void UOGGate12NativeRulerWidget::BuildDevelopmentQaCharacterViewer()
{
#if !UE_BUILD_SHIPPING
    if (!Content || !WidgetTree || !GetWorld() ||
        !GetWorld()->IsGameWorld())
        return;

    AddMessage(Content,
        TEXT("DEVELOPMENT QA â€” real imported CLOTHED Luminous V3. "
             "This is NOT a character you own, NOT a Registry package, "
             "NOT a canonical Identity or a gameplay acquisition."),
        16, Gate12RulerGold);

    UClass* QaClass = LoadClass<AActor>(nullptr,
        TEXT("/Game/Experimental/LuminousValentineV3/RuntimeQA_20261011/"
             "BP_LuminousValentineV3_CLOTHED_RuntimeQA."
             "BP_LuminousValentineV3_CLOTHED_RuntimeQA_C"));
    if (!AOGGate12CharacterPreviewStage::IsDevelopmentQaClassAllowed(QaClass))
    {
        AddMessage(Content, TEXT("Real QA source actor not installed."), 16, TextMuted);
        return;
    }

    ReleasePreviewStage();
    FActorSpawnParameters Spawn;
    Spawn.SpawnCollisionHandlingOverride =
        ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    PreviewStage = GetWorld()->SpawnActor<AOGGate12CharacterPreviewStage>(
        AOGGate12CharacterPreviewStage::StaticClass(),
        FVector(0.f, 0.f, -200000.f), FRotator::ZeroRotator, Spawn);
    if (!IsValid(PreviewStage) ||
        !PreviewStage->InitializeDevelopmentQaPreview(QaClass))
    {
        ReleasePreviewStage();
        AddMessage(Content,
            TEXT("The actual 45-part source could not initialize. "
                 "No substitute model was displayed."),
            16, TextMuted);
        return;
    }
    // This fixture exists only in non-Shipping builds. Newly loaded real
    // 45-part meshes may have outstanding GPU shader/texture compilation;
    // freezing the first frame produces an empty black render target.
    // Keep the development-only preview live while its page is visible.
    // BuildCurrentPage()/ReleasePreviewStage destroys it on navigation.
    // Canonical production thumbnails retain their separate frozen policy.
    PreviewStage->SetLiveCapture(true);
    FSlateBrush Brush;
    Brush.SetResourceObject(PreviewStage->GetLiveRenderTarget());
    Brush.ImageSize = FVector2D(512.f, 768.f);
    UImage* Image = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass());
    static const TCHAR* UiCutoutPath=TEXT(
        "/Game/UI/Gate10/Materials/M_Gate10_CharacterCaptureAlphaUI."
        "M_Gate10_CharacterCaptureAlphaUI");
    if (UMaterialInterface* Mat=LoadObject<UMaterialInterface>(
        nullptr,UiCutoutPath))
    {
        LivePreviewCutoutMaterial=UMaterialInstanceDynamic::Create(Mat,this);
        LivePreviewCutoutMaterial->SetTextureParameterValue(
            TEXT("LiveScene"),PreviewStage->GetLiveRenderTarget());
        Image->SetBrushFromMaterial(LivePreviewCutoutMaterial);
    }
    else
    {
        Image->SetBrush(Brush);
        UE_LOG(LogTemp,Warning,
            TEXT("Original character preview alpha-compositing asset missing"));
    }
    UScaleBox* Fit = WidgetTree->ConstructWidget<UScaleBox>(UScaleBox::StaticClass());
    Fit->SetStretch(EStretch::ScaleToFit);
    Fit->AddChild(Image);
    USizeBox* View = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
    View->SetMinDesiredWidth(380.f);
    View->SetMinDesiredHeight(590.f);
    View->AddChild(Fit);
    Content->AddChildToVerticalBox(View);
    AddMessage(Content,
        TEXT("Existing experimental source, not an accepted production "
             "visual binding. No canonical save data is changed."),
        14, TextMuted);
#endif
}

void UOGGate12NativeRulerWidget::RebuildRosterGrid()
{
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Session || Session->OwnedRoster.IsEmpty())
    {
        AddMessage(Content, TEXT("No owned character Manifestations."), 18, TextMuted);
        return;
    }

    if (!RosterGrid) return;
    ReleaseRosterPreviewStages();
    RosterGrid->ClearChildren();
    // A search changes the grid contents only; the keyboard never loses focus.
    TMap<FString, bool> Cached3DPreferences;
    FString PreferenceError;
    FOGPlayerProfileSettings CardProfile;
    if (!FOGPlayerProfileSettingsService::Load(
            FOGPlayerProfileSettingsService::DefaultProfilePath(),
            CardProfile, PreferenceError))
    {
        UE_LOG(LogTemp, Warning, TEXT("Character card privacy profile unavailable: %s"),
            *PreferenceError);
        // A corrupt/unknown Privacy state must not expose unapproved artwork.
        CardProfile.bSfwPresentation = true;
    }
    const bool bCardSfwPresentation = CardProfile.bSfwPresentation;
    if (!FOGGate12CharacterPresentationPreferences::LoadAll(
            FOGPlayerProfileSettingsService::DefaultProfilePath(),
            Cached3DPreferences, PreferenceError))
    {
        UE_LOG(LogTemp, Warning, TEXT("Character card preferences unavailable: %s"),
            *PreferenceError);
    }
    TArray<int32> VisibleIndices;
    for (int32 Index = 0; Index < Session->OwnedRoster.Num(); ++Index)
    {
        const FOGRosterIdentityViewModel& Identity = Session->OwnedRoster[Index];
        bool bMatches = RosterSearchQuery.IsEmpty() ||
            Identity.DisplayNameKey.Contains(RosterSearchQuery,
                ESearchCase::IgnoreCase) ||
            Identity.IdentityId.ToString().Contains(RosterSearchQuery,
                ESearchCase::IgnoreCase);
        for (const FOGRosterManifestationViewModel& M : Identity.Manifestations)
        {
            bMatches |= M.BuildLabel.Contains(RosterSearchQuery,
                ESearchCase::IgnoreCase);
        }
        if (bMatches && MatchesRosterFilters(Identity)) VisibleIndices.Add(Index);
    }
    auto LevelOf = [Session](int32 Index) -> int32
    {
        const FOGRosterIdentityViewModel& Identity = Session->OwnedRoster[Index];
        const FOGRosterManifestationViewModel* Selected =
            Identity.Manifestations.FindByPredicate(
                [&Identity](const FOGRosterManifestationViewModel& M)
                {
                    return M.ManifestationId == Identity.SelectedManifestationId;
                });
        return Selected ? Selected->Level : 0;
    };
    struct FSortKey { bool Known=false; int32 Order=0; FString Text; };
    TMap<int32,FSortKey> SortKeys;
    for (int32 Index:VisibleIndices)
    {
        const auto& Identity=Session->OwnedRoster[Index];
        const auto* Selected=Identity.Manifestations.FindByPredicate([&](const auto& M){return M.ManifestationId==Identity.SelectedManifestationId;});
        FSortKey Key;
        if (Selected)
        {
            FOGNativeUiLabel Label;
            if (RosterSortMode==1&&UOGNativeUiContentDefinition::FindLabel(TEXT("rank"),Selected->RankId,Label))
                { Key.Known=true; Key.Order=Label.DisplayOrder; Key.Text=Label.Label.ToString(); }
            else if (RosterSortMode==4&&UOGNativeUiContentDefinition::FindLabel(TEXT("world_fantasm"),Selected->WorldFantasmGradeId,Label))
                { Key.Known=true; Key.Order=Label.DisplayOrder; Key.Text=Label.Label.ToString(); }
            else if (RosterSortMode==2)
            {
                TArray<FString> Names;
                for (const auto& Class:Selected->ClassIds)
                    if (UOGNativeUiContentDefinition::FindLabel(TEXT("class"),Class,Label)) Names.Add(Label.Label.ToString());
                Names.Sort(); Key.Known=!Names.IsEmpty(); Key.Text=FString::Join(Names,TEXT(" / "));
            }
            else if (RosterSortMode==3&&!Selected->CurrentRarity.IsNone())
            {
                static const TArray<FName> Order={TEXT("R"),TEXT("SR"),TEXT("SSR"),TEXT("UR"),TEXT("LR"),TEXT("MR")};
                Key.Order=Order.IndexOfByKey(Selected->CurrentRarity); Key.Known=Key.Order!=INDEX_NONE;
                Key.Text=Selected->CurrentRarity.ToString();
            }
        }
        SortKeys.Add(Index,MoveTemp(Key));
    }
    VisibleIndices.Sort([this, Session, &LevelOf, &SortKeys](int32 A, int32 B)
    {
        const FOGRosterIdentityViewModel& Left = Session->OwnedRoster[A];
        const FOGRosterIdentityViewModel& Right = Session->OwnedRoster[B];
        if (Left.bFavorite!=Right.bFavorite) return Left.bFavorite;
        if (RosterSortMode>=1&&RosterSortMode<=4)
        {
            const auto& L=SortKeys.FindChecked(A); const auto& R=SortKeys.FindChecked(B);
            if (L.Known!=R.Known) return L.Known;
            const int32 Order=L.Order==R.Order?L.Text.Compare(R.Text,ESearchCase::IgnoreCase):(L.Order<R.Order?-1:1);
            if (Order!=0) return bRosterDescending?Order>0:Order<0;
        }
        if (RosterSortMode == 5 && LevelOf(A) != LevelOf(B))
            return bRosterDescending ? LevelOf(A) < LevelOf(B) : LevelOf(A) > LevelOf(B);
        if (RosterSortMode == 6 &&
            Left.ManifestationCount != Right.ManifestationCount)
            return bRosterDescending ? Left.ManifestationCount < Right.ManifestationCount : Left.ManifestationCount > Right.ManifestationCount;
        const FString L = Left.DisplayNameKey.IsEmpty()
            ? Left.IdentityId.ToString() : Left.DisplayNameKey;
        const FString R = Right.DisplayNameKey.IsEmpty()
            ? Right.IdentityId.ToString() : Right.DisplayNameKey;
        const int32 Compared = L.Compare(R, ESearchCase::IgnoreCase);
        return Compared == 0
            ? Left.IdentityId.ToString().Compare(
                Right.IdentityId.ToString(), ESearchCase::CaseSensitive) < 0
            : (bRosterDescending ? Compared > 0 : Compared < 0);
    });

    // Exactly three TALL character portraits filling the full portrait
    // page. 144 Slate units previously used barely half its available
    // width; 262 x 3 plus gutters fits the 840-unit content viewport.
    const float AvailableWidth=Content?Content->GetCachedGeometry().GetLocalSize().X:0.f;
    const int32 Columns = RosterColumns==2 ? 2 : 3;
    const float CardWidth=AvailableWidth>200.f?FMath::Max(60.f,(AvailableWidth-(Columns+1)*10.f)/Columns):262.f;
    const float CardHeight = CardWidth / GetApprovedRosterCardRatio();
    if (VisibleIndices.IsEmpty())
    {
        auto* Empty=WidgetTree->ConstructWidget<UTextBlock>();
        Empty->SetText(NSLOCTEXT("NoWorld","RosterNoMatches","No characters match these filters."));
        FOGNativeUiStyle::StyleText(*Empty,EOGNativeTextRole::Body);
        RosterGrid->AddChildToUniformGrid(Empty,0,0);
    }
    for (int32 Position = 0; Position < VisibleIndices.Num(); ++Position)
    {
        const int32 Index = VisibleIndices[Position];
        const FOGRosterIdentityViewModel& Identity = Session->OwnedRoster[Index];
        USizeBox* Fixed = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
        Fixed->SetWidthOverride(CardWidth);
        Fixed->SetHeightOverride(CardHeight);

        UOGGate12RulerActionButton* Button =
            WidgetTree->ConstructWidget<UOGGate12RulerActionButton>(
                UOGGate12RulerActionButton::StaticClass());
        Button->RulerWidget = this;
        Button->ActionId = FString::Printf(TEXT("identity/%d"), Index);
        Button->OnClicked.AddDynamic(Button, &UOGGate12RulerActionButton::InvokeAction);
        Button->SetBackgroundColor(FLinearColor(0.07f, 0.075f, 0.09f, 1.0f));

        const FOGRosterManifestationViewModel* Selected =
            Identity.Manifestations.FindByPredicate(
                [&Identity](const FOGRosterManifestationViewModel& Candidate)
                {
                    return Candidate.ManifestationId == Identity.SelectedManifestationId;
                });
        const FName Rarity = Selected ? Selected->CurrentRarity : NAME_None;
        const FNativeRarityColors RarityColors = ResolveRarity(Rarity);
        UBorder* AngularFrameBase = WidgetTree->ConstructWidget<UBorder>(
            UBorder::StaticClass());
        AngularFrameBase->SetBrushColor(RarityColors.Frame);
        if (auto* Style=UOGReactiveUiSubsystem::Find(this)) Style->PreserveOriginal(AngularFrameBase);
        AngularFrameBase->SetPadding(FMargin(1.5f));

        UVerticalBox* CardBody = WidgetTree->ConstructWidget<UVerticalBox>(
            UVerticalBox::StaticClass());
        auto CardCaption=[this,CardBody](const FString& Value,int32 Size,FLinearColor Color,bool Semantic=false)
        {
            auto* Caption=WidgetTree->ConstructWidget<UTextBlock>();
            Caption->SetText(FText::FromString(Value));Caption->SetFont(Gate10Type(Size,false,Size>=18));
            Caption->SetColorAndOpacity(Color);Caption->SetAutoWrapText(true);
            Caption->SetJustification(ETextJustify::Center);
            CardBody->AddChildToVerticalBox(Caption)->SetPadding(FMargin(7,5));
            if (Semantic) if (auto* Style=UOGReactiveUiSubsystem::Find(this)) Style->PreserveOriginal(Caption);
        };
        if (RarityColors.bKnown)
        {
            CardCaption(Rarity.ToString(),19,RarityColors.Badge,true);
        }
        const FOGGate12CharacterVisualEntry* Entry = Selected && VisualCatalog
            ? VisualCatalog->FindExact(Identity.IdentityId,
                Selected->ActiveVersionId,GetVisualPackageHost()) : nullptr;
        const bool bCard3D = Selected && Cached3DPreferences.FindRef(
            FOGGate12CharacterPresentationPreferences::MakeKey(
                Session->BoundRulerId, Identity.IdentityId,
                Selected->ManifestationId));
        UTexture* CardTexture = nullptr;
        TUniquePtr<FOGDefinitionConsumerLease> CardArtworkLease;
        FVector2D CardImageSize(512.0f, 768.0f);
        if (bCard3D && Entry && !Entry->GenuineCharacterPreviewClass.IsNull()
            && RosterPreviewStages.Num() < 6 && GetWorld())
        {
            FActorSpawnParameters Spawn;
            Spawn.SpawnCollisionHandlingOverride =
                ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
            AOGGate12CharacterPreviewStage* Stage =
                GetWorld()->SpawnActor<AOGGate12CharacterPreviewStage>(
                    AOGGate12CharacterPreviewStage::StaticClass(),
                    FVector(static_cast<float>(Position * 400),
                            0.0f, -200000.0f),
                    FRotator::ZeroRotator, Spawn);
            if (IsValid(Stage) &&
                Stage->InitializeApprovedPreview(Entry->GenuineCharacterPreviewClass,
                    Session->BoundRulerId, Identity.IdentityId,
                    Selected->ActiveVersionId, Selected->ManifestationId,
                    bCardSfwPresentation))
            {
                Stage->SetLiveCapture(false);
                RosterPreviewStages.Add(Stage);
                CardTexture = Stage->GetLiveRenderTarget();
            }
            else if (IsValid(Stage))
                Stage->Destroy();
        }
        else if (!bCard3D && Entry)
        {
            const auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
            if (auto* OriginalArt=UOGGate12CharacterVisualCatalog::LoadExactArtwork(*Entry,
                    Identity.IdentityId,Selected->ActiveVersionId,bCardSfwPresentation,
                    Core?Core->GetOptionalPackageHost():nullptr,CardArtworkLease))
            {
                CardTexture = OriginalArt;
                CardImageSize = FVector2D(
                    OriginalArt->GetSizeX(), OriginalArt->GetSizeY());
            }
        }
        if (CardTexture)
        {
            UImage* Portrait = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass());
            FSlateBrush ArtBrush;
            ArtBrush.SetResourceObject(CardTexture);
            ArtBrush.ImageSize = CardImageSize;
            Portrait->SetBrush(ArtBrush);
            if (CardArtworkLease)
            {
                LeasedRosterArtwork.Add(Portrait);
                RosterArtworkLeases.Add(MoveTemp(CardArtworkLease));
            }
            UScaleBox* FitArt = WidgetTree->ConstructWidget<UScaleBox>(
                UScaleBox::StaticClass());
            FitArt->SetStretch(EStretch::ScaleToFit);
            FitArt->AddChild(Portrait);
            UVerticalBoxSlot* PictureSlot = CardBody->AddChildToVerticalBox(FitArt);
            PictureSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        }
        else
        {
            UVerticalBoxSlot* Spacer = CardBody->AddChildToVerticalBox(
                WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass()));
            Spacer->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
            AddMessage(CardBody,
                bCard3D ? TEXT("3D PREVIEW UNAVAILABLE - OPEN CARD")
                : bCardSfwPresentation ? TEXT("SFW ART NOT INSTALLED")
                                       : TEXT("ORIGINAL ART NOT INSTALLED"),
                12, TextMuted);
        }
        CardCaption(Identity.DisplayNameKey.IsEmpty()?TEXT("Unnamed character"):Identity.DisplayNameKey,19,TextMain);
        CardCaption(Selected?FString::Printf(TEXT("Lv. %d  ·  %d Manifestations"),Selected->Level,Identity.ManifestationCount):
            FString::Printf(TEXT("%d Manifestations"),Identity.ManifestationCount),15,TextMuted);
        Button->AddChild(CardBody);
        AngularFrameBase->AddChild(FOGNativeUiStyle::Surface(*WidgetTree,Button,EOGNativeSurface::Hero));
        Fixed->AddChild(AngularFrameBase);
        RosterGrid->AddChildToUniformGrid(Fixed, Position / Columns, Position % Columns);
    }
}



void UOGGate12NativeRulerWidget::BuildTerritory()
{
    UGameInstance* GI = GetGameInstance();
    const UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Session) return;

    const FOGTerritoryViewModel& Territory = Session->TerritoryProjection;
    AddMessage(Content,
        FString::Printf(TEXT("%d territories"),
            Territory.Territories.Num()), 19, TextMain);


    // A real interactive known-trail viewport, not the fictional landscape
    // from the Gate10 concept. Future accepted Gate02 map tiles can overlay
    // this coordinate-true viewport without replacing its pan/zoom input.
    AddMessage(Content, TEXT("KNOWN EXPLORATION"), 20, Gate12RulerGold);
    TerritoryMapWidget = WidgetTree->ConstructWidget<UOGGate12ExploredMapWidget>(
        UOGGate12ExploredMapWidget::StaticClass(), TEXT("ActualKnownTerritoryViewport"));
    if (const UWorld* World = GetWorld())
    {
        const APlayerController* PC = World->GetFirstPlayerController();
        const AOGWorldPrototypeCharacter* Pawn =
            PC ? Cast<AOGWorldPrototypeCharacter>(PC->GetPawn()) : nullptr;
        if (Pawn)
        {
            const FVector Position = Pawn->GetActorLocation();
            TerritoryMapWidget->SetKnownWorldTrail(
                Pawn->GetVisitedMapTrailForHud(),
                FVector2D(Position.X,Position.Y));
        }
    }
    UBorder* MapFrame = WidgetTree->ConstructWidget<UBorder>(
        UBorder::StaticClass(), TEXT("TerritoryNativeMapFrame"));
    MapFrame->SetBrushColor(FLinearColor(.008f,.007f,.014f,1.f));
    MapFrame->SetPadding(FMargin(1.f));
    UOverlay* MapLayers=WidgetTree->ConstructWidget<UOverlay>(
        UOverlay::StaticClass(),TEXT("TerritoryRealMapAndOrnament"));
    // A UserWidget containing only an unbounded Border can otherwise have
    // zero desired size. Allocate real paint geometry for the graticule and
    // accurate known exploration trail; never fake terrain/map discoveries.
    USizeBox* MapPaintBounds=WidgetTree->ConstructWidget<USizeBox>(
        USizeBox::StaticClass(),TEXT("TerritoryRealMapSlatePaintBounds"));
    MapPaintBounds->SetMinDesiredWidth(380.f);
    MapPaintBounds->SetMinDesiredHeight(710.f);
    MapPaintBounds->AddChild(TerritoryMapWidget);
    UOverlaySlot* MapFill=MapLayers->AddChildToOverlay(MapPaintBounds);
    MapFill->SetHorizontalAlignment(HAlign_Fill);
    MapFill->SetVerticalAlignment(VAlign_Fill);
    UOGGate12GothicChromeWidget* MapEtch=
        WidgetTree->ConstructWidget<UOGGate12GothicChromeWidget>(
            UOGGate12GothicChromeWidget::StaticClass());
    MapEtch->Configure(FLinearColor(.58f,.54f,.61f,1.f),INDEX_NONE,false);
    MapEtch->SetVisibility(ESlateVisibility::HitTestInvisible);
    UOverlaySlot* MapEtchFill=MapLayers->AddChildToOverlay(MapEtch);
    MapEtchFill->SetHorizontalAlignment(HAlign_Fill);
    MapEtchFill->SetVerticalAlignment(VAlign_Fill);
    if (!TerritoryMapWidget->HasKnownTrail())
    {
        UTextBlock* Unexplored=WidgetTree->ConstructWidget<UTextBlock>(
            UTextBlock::StaticClass(),TEXT("RealUnknownGeographyState"));
        Unexplored->SetText(FText::FromString(TEXT("UNDISCOVERED WORLD")));
        Unexplored->SetJustification(ETextJustify::Center);
        Unexplored->SetColorAndOpacity(FSlateColor(
            FLinearColor(.57f,.55f,.63f,.89f)));
        Unexplored->SetFont(Gate10Type(29,true,true));
        Unexplored->SetVisibility(ESlateVisibility::HitTestInvisible);
        UOverlaySlot* Empty=MapLayers->AddChildToOverlay(Unexplored);
        Empty->SetHorizontalAlignment(HAlign_Center);
        Empty->SetVerticalAlignment(VAlign_Center);
    }
    MapFrame->AddChild(MapLayers);
    USizeBox* MapHeight = WidgetTree->ConstructWidget<USizeBox>(
        USizeBox::StaticClass(),TEXT("TerritoryMapViewportHeight"));
    MapHeight->SetMinDesiredHeight(710.f);
    MapHeight->AddChild(MapFrame);
    Content->AddChildToVerticalBox(MapHeight)->SetPadding(FMargin(3.f,4.f,3.f,5.f));
    UHorizontalBox* MapTools=WidgetTree->ConstructWidget<UHorizontalBox>(
        UHorizontalBox::StaticClass(),TEXT("FrozenTerritoryMapTools"));
    Content->AddChildToVerticalBox(MapTools);
    for (const TPair<FString,FString>& Tool :
        {TPair<FString,FString>(TEXT("+"),TEXT("map/zoom-in")),
         TPair<FString,FString>(TEXT("-"),TEXT("map/zoom-out")),
         TPair<FString,FString>(TEXT("CENTER"),TEXT("map/center"))})
    {
        UVerticalBox* ToolCell=WidgetTree->ConstructWidget<UVerticalBox>(
            UVerticalBox::StaticClass());
        MapTools->AddChildToHorizontalBox(ToolCell)
            ->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        AddAction(ToolCell,Tool.Key,Tool.Value);
    }
    if (!TerritoryMapWidget->HasKnownTrail())
        AddMessage(Content,
            TEXT("No mapped path has been discovered in this world yet."),
            13, TextMuted);
    else
        AddMessage(Content,
            TEXT("Known traversed path only. Drag to pan; pinch controls and scroll to zoom. Undiscovered geography remains hidden."),
            12, TextMuted);
    BuildDiplomacy(*Session);
    if (Territory.Territories.IsEmpty())
    {
        ResetTerritoryProjectOrders();
        AddMessage(Content,
            TEXT("No territories are owned in this world."),
            17, TextMuted);
        return;
    }

    // Existing authoritative view-model overlays are navigation/filter state;
    // no fictional coordinates, world map tiles or terrain are generated.
    AddMessage(Content, TEXT("ANALYTICAL OVERLAY"), 16, Gate12RulerGold);
    for (int32 Index = 0; Index < Territory.AnalyticalOverlays.Num(); ++Index)
    {
        const FName Overlay = Territory.AnalyticalOverlays[Index];
        AddAction(Content,
            FString::Printf(TEXT("%s%s"),
                Index == SelectedTerritoryOverlayIndex ? TEXT("> ") : TEXT(""),
                *Overlay.ToString()),
            FString::Printf(TEXT("overlay/%d"), Index));
    }

    AddMessage(Content, TEXT("MY TERRITORIES"), 16, Gate12RulerGold);
    const FOGTerritorySummaryViewModel* Chosen = nullptr;
    for (int32 Index = 0; Index < Territory.Territories.Num(); ++Index)
    {
        const FOGTerritorySummaryViewModel& Entry = Territory.Territories[Index];
        if (Entry.TerritoryId == SelectedTerritoryId ||
            (!SelectedTerritoryId.IsValid() && Index == 0))
            Chosen = &Entry;

        AddAction(Content,
            FString::Printf(TEXT("%s  %s  (%s)%s"),
                Entry.bMainTerritory ? TEXT("MAIN") : TEXT("REGION"),
                *Entry.TerritoryId.ToString(),
                *Entry.ControlState.ToString(),
                Entry.bContested ? TEXT(" [CONTESTED]") : TEXT("")),
            FString::Printf(TEXT("territory/%d"), Index));
    }

    // The selected GUID may belong to a world that was replaced through
    // recovery. Never show stale details; fall back to a real current row.
    if (!Chosen && !Territory.Territories.IsEmpty())
        Chosen = &Territory.Territories[0];

    if (Chosen)
    {
        AddMessage(Content, TEXT("SELECTED HOLDING"), 18, Gate12RulerGold);
        AddMessage(Content,
            FString::Printf(TEXT("Territory ID: %s"), *Chosen->TerritoryId.ToString()),
            15, TextMain);
        AddMessage(Content,
            FString::Printf(TEXT("Control: %s / Domain: %s"),
                *Chosen->ControlState.ToString(), *Chosen->DomainState.ToString()),
            15, TextMuted);
        if (Chosen->RootLocationId.IsValid())
            AddMessage(Content,
                FString::Printf(TEXT("Root location: %s"),
                    *Chosen->RootLocationId.ToString()), 15, TextMuted);
        if (Chosen->bContested)
            AddMessage(Content, TEXT("Control is contested."), 15, Gate12RulerGold);
        SelectedTerritoryId = Chosen->TerritoryId;
        BuildTerritoryProjectOrders(*Session, *Chosen);
        BuildGathering(*Session,*Chosen);
    }

    AddMessage(Content,
        TEXT("Interactive geographic imagery will appear only when a verified "
             "Gate 02 location/terrain map is installed. No placeholder coordinates."),
        14, TextMuted);
}

void UOGGate12NativeRulerWidget::BuildRecords()
{
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Session) return;
    UOGNarrativeSessionSubsystem* Narrative = GI ? GI->GetSubsystem<UOGNarrativeSessionSubsystem>() : nullptr;
    if (bNarrativeJournalOpen || (Narrative && Narrative->HasOpenSubject()))
    {
        BuildNarrativeJournal();
        return;
    }
    if (RecordsSection==4) { BuildContentPackages(*Session); return; }
    AddAction(Content, TEXT("QUEST JOURNAL"), TEXT("narrative/open"));
    if (RecordsSection<0) AddAction(Content,TEXT("CONTENT LIBRARY"),TEXT("records/packages"));

    // Frozen Gate10 Records: a 2x2 native UMG section board with independent
    // real buttons and a canonical detail panel. The illustrated mockup
    // content is not carried over. Exact black frame/panel geometry is live.
    static const TCHAR* Titles[4] = {
        TEXT("REPORTS"), TEXT("CHRONICLE"), TEXT("CODEX"), TEXT("INTELLIGENCE")
    };
    static const TCHAR* IconMarks[4] = {
        TEXT("âœ§"), TEXT("â™œ"), TEXT("â—‡"), TEXT("â—ˆ")
    };
    static const TCHAR* Subtitles[4] = {
        TEXT("AUTHORITATIVE REPORTS"), TEXT("KNOWN HISTORY"),
        TEXT("DISCOVERED KNOWLEDGE"), TEXT("KNOWN INTELLIGENCE")
    };
    // The common approved Gate10 page chapter header is already painted
    // by BuildCurrentPage. Do not duplicate a giant RECORDS title above
    // the four native sections and push meaningful content offscreen.
    UUniformGridPanel* Board = WidgetTree->ConstructWidget<UUniformGridPanel>(
        UUniformGridPanel::StaticClass(), TEXT("FrozenRecordsFourSectionBoard"));
    Board->SetSlotPadding(FMargin(7.f,9.f));
    // The four cards are a navigation HUB, not persistent tabs above a
    // miniature detail panel. Each selected section owns the whole page.
    if (RecordsSection < 0)
    {
        Content->AddChildToVerticalBox(Board);
    for (int32 Index=0; Index<4; ++Index)
    {
        const bool bActive = false;
        UBorder* Frame = WidgetTree->ConstructWidget<UBorder>(
            UBorder::StaticClass());
        // Preserve the Gacha's restrained obsidian + etched metal instead of
        // four opaque grey placeholders that obscured the approved layout.
        Frame->SetBrushColor(bActive
            ? FLinearColor(.003f,.002f,.006f,1.f)
            : FLinearColor(.001f,.001f,.002f,1.f));
        Frame->SetPadding(FMargin(1.f));
        Frame->SetHorizontalAlignment(HAlign_Fill);
        Frame->SetVerticalAlignment(VAlign_Fill);
        UOGGate12RulerActionButton* Button =
            WidgetTree->ConstructWidget<UOGGate12RulerActionButton>(
                UOGGate12RulerActionButton::StaticClass());
        Button->RulerWidget = this;
        Button->ActionId = FString::Printf(TEXT("records/%d"), Index);
        Button->SetBackgroundColor(FLinearColor(0.f,0.f,0.f,0.f));
        Button->OnClicked.AddDynamic(
            Button, &UOGGate12RulerActionButton::InvokeAction);
        UVerticalBox* Face = WidgetTree->ConstructWidget<UVerticalBox>(
            UVerticalBox::StaticClass());
        UTextBlock* Crest = WidgetTree->ConstructWidget<UTextBlock>(
            UTextBlock::StaticClass());
        Crest->SetText(FText::FromString(IconMarks[Index]));
        Crest->SetJustification(ETextJustify::Center);
        Crest->SetColorAndOpacity(FSlateColor(bActive
            ? FLinearColor(.87f,.85f,.91f,1.f)
            : FLinearColor(.55f,.53f,.61f,1.f)));
        Crest->SetFont(Gate10Type(53,false,true));
        UVerticalBoxSlot* CrestSlot=Face->AddChildToVerticalBox(Crest);
        CrestSlot->SetPadding(FMargin(0.f,10.f,0.f,2.f));
        CrestSlot->SetHorizontalAlignment(HAlign_Fill);
        UTextBlock* Title = WidgetTree->ConstructWidget<UTextBlock>(
            UTextBlock::StaticClass());
        Title->SetText(FText::FromString(Titles[Index]));
        Title->SetJustification(ETextJustify::Center);
        Title->SetColorAndOpacity(FSlateColor(TextMain));
        Title->SetFont(Gate10Type(
            Index==3 ? 26 : 31,true,true));
        UVerticalBoxSlot* TitleSlot=Face->AddChildToVerticalBox(Title);
        TitleSlot->SetPadding(FMargin(0.f,4.f));
        TitleSlot->SetHorizontalAlignment(HAlign_Fill);
        UTextBlock* Sub = WidgetTree->ConstructWidget<UTextBlock>(
            UTextBlock::StaticClass());
        Sub->SetText(FText::FromString(Subtitles[Index]));
        Sub->SetJustification(ETextJustify::Center);
        Sub->SetAutoWrapText(true);
        Sub->SetWrapTextAt(212.f);
        Sub->SetColorAndOpacity(FSlateColor(TextMuted));
        Sub->SetFont(Gate10Type(18,false,true));
        UVerticalBoxSlot* SubtitleSlot=Face->AddChildToVerticalBox(Sub);
        SubtitleSlot->SetHorizontalAlignment(HAlign_Fill);
        SubtitleSlot->SetPadding(FMargin(6.f,4.f,6.f,6.f));
        UTextBlock* RealCount=WidgetTree->ConstructWidget<UTextBlock>(
            UTextBlock::StaticClass());
        FString RealSummary;
        if (Index==0)
            RealSummary=FString::Printf(TEXT("%d VERIFIED"),
                Session->RecordsProjection.ReportCount);
        else if (Index==1)
            RealSummary=FString::Printf(TEXT("%d KNOWN"),
                Session->ChronicleProjection.Num());
        else if (Index==2)
            RealSummary=TEXT("DISCOVERIES & KNOWLEDGE");
        else
            RealSummary=FString::Printf(TEXT("%d KNOWN"),
                Session->IntelligenceProjection.Num());
        RealCount->SetText(FText::FromString(RealSummary));
        RealCount->SetJustification(ETextJustify::Center);
        RealCount->SetAutoWrapText(true);
        RealCount->SetWrapTextAt(212.f);
        RealCount->SetColorAndOpacity(FSlateColor(
            FLinearColor(.68f,.66f,.74f,1.f)));
        RealCount->SetFont(Gate10Type(22,false,true));
        UVerticalBoxSlot* CountSlot=Face->AddChildToVerticalBox(RealCount);
        CountSlot->SetHorizontalAlignment(HAlign_Fill);
        CountSlot->SetPadding(FMargin(6.f,12.f,6.f,9.f));
        // Real native text stays interactive, while the Gacha-style black
        // panel prevents the default UButton Slate grey from filling the
        // frozen Records card. The etching must paint ABOVE the hit surface.
        UBorder* BlackCard=WidgetTree->ConstructWidget<UBorder>(
            UBorder::StaticClass());
        BlackCard->SetBrushColor(bActive
            ? FLinearColor(.005f,.003f,.008f,1.f)
            : FLinearColor(.0015f,.0013f,.003f,1.f));
        BlackCard->SetVerticalAlignment(VAlign_Center);
        BlackCard->SetHorizontalAlignment(HAlign_Fill);
        BlackCard->SetPadding(FMargin(6.f,10.f,6.f,10.f));
        BlackCard->AddChild(Face);
        CenterNativeButton(Button,BlackCard);
        UOverlay* OrnamentedRecord=WidgetTree->ConstructWidget<UOverlay>(
            UOverlay::StaticClass());
        UOGGate12GothicChromeWidget* Etching=
            WidgetTree->ConstructWidget<UOGGate12GothicChromeWidget>(
                UOGGate12GothicChromeWidget::StaticClass());
        Etching->Configure(bActive
            ? FLinearColor(.68f,.65f,.74f,1.f)
            : FLinearColor(.43f,.40f,.48f,1.f),INDEX_NONE,bActive);
        UOverlaySlot* RecordButtonFill=
            OrnamentedRecord->AddChildToOverlay(Button);
        RecordButtonFill->SetHorizontalAlignment(HAlign_Fill);
        RecordButtonFill->SetVerticalAlignment(VAlign_Fill);
        // Decoration is render-only. Put above the button so the native
        // Slate button brushes cannot occlude the shared gothic filigree.
        Etching->SetVisibility(ESlateVisibility::HitTestInvisible);
        UOverlaySlot* RecordEtchingFill=
            OrnamentedRecord->AddChildToOverlay(Etching);
        RecordEtchingFill->SetHorizontalAlignment(HAlign_Fill);
        RecordEtchingFill->SetVerticalAlignment(VAlign_Fill);
        Frame->AddChild(OrnamentedRecord);
        USizeBox* Size = WidgetTree->ConstructWidget<USizeBox>(
            USizeBox::StaticClass());
        // Every Records tile MUST have identical actual geometry; minimum
        // desired height leaves mixed-length text cards unequal on screen.
        Size->SetHeightOverride(400.f);
        Size->AddChild(Frame);
        UUniformGridSlot* RecordCell=
            Board->AddChildToUniformGrid(Size, Index/2, Index%2);
        RecordCell->SetHorizontalAlignment(HAlign_Fill);
        RecordCell->SetVerticalAlignment(VAlign_Fill);
    }
        return;
    }

    AddAction(Content, TEXT("BACK TO RECORDS"), TEXT("records/back"));
    UBorder* DetailFrame = WidgetTree->ConstructWidget<UBorder>(
        UBorder::StaticClass(), TEXT("RecordsCanonicalDetailFrame"));
    DetailFrame->SetBrushColor(FLinearColor(.002f,.0015f,.004f,1.f));
    DetailFrame->SetPadding(FMargin(1.f));
    UBorder* DetailDark = WidgetTree->ConstructWidget<UBorder>(
        UBorder::StaticClass(), TEXT("RecordsCanonicalDetailBlack"));
    DetailDark->SetBrushColor(FLinearColor(.0012f,.0010f,.002f,1.f));
    DetailDark->SetVerticalAlignment(VAlign_Center);
    DetailDark->SetPadding(FMargin(8.f,10.f));
    UOverlay* DetailLayers=WidgetTree->ConstructWidget<UOverlay>(
        UOverlay::StaticClass(),TEXT("RecordsCanonicalDetailGothicLayers"));
    DetailLayers->AddChildToOverlay(DetailDark);
    UOGGate12GothicChromeWidget* DetailRails=
        WidgetTree->ConstructWidget<UOGGate12GothicChromeWidget>(
            UOGGate12GothicChromeWidget::StaticClass());
    DetailRails->Configure(FLinearColor(.56f,.54f,.65f,1.f),
        INDEX_NONE,false);
    DetailRails->SetVisibility(ESlateVisibility::HitTestInvisible);
    DetailLayers->AddChildToOverlay(DetailRails);
    DetailFrame->AddChild(DetailLayers);
    UVerticalBox* Detail = WidgetTree->ConstructWidget<UVerticalBox>(
        UVerticalBox::StaticClass(), TEXT("RecordsActualKnowledgeDetail"));
    DetailDark->AddChild(Detail);
    USizeBox* DetailHeight = WidgetTree->ConstructWidget<USizeBox>(
        USizeBox::StaticClass(), TEXT("RecordsGachaLanguageDetailedPanel"));
    // Long Reports/Chronicle/Intelligence histories are independent scrolling
    // pages, not clipped to the 380px footer of a four-card overview.
    DetailHeight->SetMinDesiredHeight(980.f);
    DetailHeight->AddChild(DetailFrame);
    Content->AddChildToVerticalBox(DetailHeight)
        ->SetPadding(FMargin(7.f,13.f,7.f,10.f));
    AddMessage(Detail, Titles[FMath::Clamp(RecordsSection,0,3)], 20, TextMain);

    FString Error;
    if ((RecordsSection == 0 || RecordsSection == 1 || RecordsSection == 3) &&
        !Session->RefreshRecordsDetail(Error))
    {
        AddMessage(Detail, Error.IsEmpty()
            ? TEXT("Canonical Records unavailable.") : Error, 16, TextMuted);
        return;
    }
    switch (RecordsSection)
    {
    case 0:
    {
        if (ExpandedReportOwner != Session->BoundRulerId)
        {
            ExpandedReportOwner = Session->BoundRulerId;
            ExpandedReportId = FOGEntityId();
        }
        auto* Core = GI ? GI->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
        auto* Store = Core ? Core->GetWorldStore() : nullptr;
        if (!Core || !Store)
        {
            AddMessage(Detail, TEXT("World reports are unavailable."), 16, TextMuted);
            break;
        }
        AddMessage(Detail,
            FString::Printf(TEXT("%d verified reports / %d unacknowledged"),
                Session->RecordsProjection.ReportCount,
                Session->RecordsProjection.UnacknowledgedReportCount),
            18, TextMain);
        if (Session->ReportProjection.IsEmpty())
        {
            AddMessage(Detail, TEXT("No reports in this world."), 16, TextMuted);
        }
        for (const FOGReportRecord& Report : Session->ReportProjection)
        {
            FOGReportPresentation View;
            const bool bExpanded = ExpandedReportId == Report.ReportId;
            if (!FOGReportPresentation::Read(*Store, Session->BoundRulerId, Report, Core->GetCanonicalWorldTick(),
                bExpanded, View, Error)) continue;

            const FString Status = View.bUrgent ? TEXT("Urgent") : Report.bAcknowledged ? TEXT("Read") : TEXT("Unread");
            AddMessage(Detail, View.Summary, 18, Report.bAcknowledged ? TextMuted : TextMain);
            AddMessage(Detail, FString::Printf(TEXT("%s · World tick %lld"), *Status,
                static_cast<long long>(Report.CreatedWorldTick)), 15, TextMuted);
            if (View.DeadlineWorldTick >= 0)
                AddMessage(Detail, FString::Printf(TEXT("Reclaim by World tick %lld"),
                    static_cast<long long>(View.DeadlineWorldTick)), 16, TextMain);
            if (bExpanded)
            {
                if (View.Analysis.IsEmpty()) AddMessage(Detail, TEXT("No further information is known."), 16, TextMuted);
                for (const FString& Line : View.Analysis) AddMessage(Detail, Line, 16, TextMain);
            }
            const FString Key = Report.ReportId.ToString();
            AddAction(Detail, bExpanded ? TEXT("CLOSE ANALYSIS") : TEXT("ANALYSIS"), TEXT("report/analysis/") + Key);
            if (!Report.bAcknowledged) AddAction(Detail, TEXT("ACKNOWLEDGE REPORT"), TEXT("report/ack/") + Key);
        }
        break;
    }
    case 1:
        if (Session->ChronicleProjection.IsEmpty())
            AddMessage(Detail, TEXT("No known Chronicle entries."), 16, TextMuted);
        for (const FOGChronicleEntryViewModel& Event : Session->ChronicleProjection)
            AddMessage(Detail,
                FString::Printf(TEXT("%s  /  world tick %lld"),
                    *Event.EventType.ToString(), Event.WorldTick),
                16, TextMain);
        break;
    case 2:
        BuildNarrativeCodex(Detail);
        break;
    case 3:
        if (Session->IntelligenceProjection.IsEmpty())
            AddMessage(Detail, TEXT("No known Intelligence entries."), 16, TextMuted);
        for (const FOGIntelligenceEntryViewModel& Entry : Session->IntelligenceProjection)
        {
            // Preserve the actual owner-scoped projection status. Do not
            // reveal raw values or infer a source from authoritative world data.
            const FString Belief = FOGReportPresentation::KnowledgeStateLabel(Entry.Knowledge.KnowledgeState);
            AddMessage(Detail, FString::Printf(TEXT("%s / %s"), *Entry.FactKey.ToString(),
                Belief.IsEmpty() ? TEXT("Unknown") : *Belief), 16, TextMain);
        }
        break;
    }
}

void UOGGate12NativeRulerWidget::LoadSelectedPresentationPreference(
    const UOGGate12RulerSessionSubsystem* Session, FString& OutError)
{
    OutError.Reset();
    bPrefer3DCharacterPresentation = false;
    if (!Session || !Session->IsBoundToStoredRuler() ||
        !Session->OwnedRoster.IsValidIndex(OpenIdentityIndex))
        return;

    const FOGRosterIdentityViewModel& Identity =
        Session->OwnedRoster[OpenIdentityIndex];
    const FOGRosterManifestationViewModel* Owned =
        Identity.Manifestations.FindByPredicate(
            [&Identity](const FOGRosterManifestationViewModel& M)
            {
                return M.ManifestationId == Identity.SelectedManifestationId;
            });
    if (!Owned || Owned->bLocked) return;

    FOGGate12CharacterPresentationPreferences::Load(
        FOGPlayerProfileSettingsService::DefaultProfilePath(),
        Session->BoundRulerId, Identity.IdentityId,
        Owned->ManifestationId, bPrefer3DCharacterPresentation, OutError);
}

void UOGGate12NativeRulerWidget::AddCharacterVisual(
    UVerticalBox* Parent, const FOGRosterIdentityViewModel& Identity,
    bool bThreeDimensional)
{
    ReleasePreviewStage();
    if (!Parent || !VisualCatalog || !GetWorld())
    {
        AddMessage(Parent, TEXT("Character visual package is not installed."), 15, TextMuted);
        return;
    }

    const UGameInstance* GI = GetGameInstance();
    const UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Session || !Session->IsBoundToStoredRuler())
    {
        AddMessage(Parent, TEXT("No verified Ruler for character preview."), 15, TextMuted);
        return;
    }

    const FOGRosterManifestationViewModel* Selected =
        Identity.Manifestations.FindByPredicate(
            [&Identity](const FOGRosterManifestationViewModel& Item)
            {
                return Item.ManifestationId == Identity.SelectedManifestationId;
            });
    if (!Selected)
    {
        AddMessage(Parent, TEXT("No verified selected Manifestation."), 15, TextMuted);
        return;
    }

    const FOGGate12CharacterVisualEntry* Entry =
        VisualCatalog->FindExact(Identity.IdentityId, Selected->ActiveVersionId,GetVisualPackageHost());
    if (!Entry)
    {
        AddMessage(Parent, TEXT("No unambiguous approved visual package for this version."), 15, TextMuted);
        return;
    }

    FOGPlayerProfileSettings DetailProfile;
    FString ProfileError;
    if (!FOGPlayerProfileSettingsService::Load(
            FOGPlayerProfileSettingsService::DefaultProfilePath(),
            DetailProfile, ProfileError))
        DetailProfile.bSfwPresentation = true;
    const bool bDetailSfwPresentation = DetailProfile.bSfwPresentation;

    FSlateBrush Brush;
    TUniquePtr<FOGDefinitionConsumerLease> ArtworkLease;
    if (bThreeDimensional)
    {
        if (Entry->GenuineCharacterPreviewClass.IsNull())
        {
            AddMessage(Parent, TEXT("Genuine 3D character preview not yet installed."), 15, TextMuted);
            return;
        }
        FActorSpawnParameters Spawn;
        Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        PreviewStage = GetWorld()->SpawnActor<AOGGate12CharacterPreviewStage>(
            AOGGate12CharacterPreviewStage::StaticClass(),
            FVector(0.0f, 0.0f, -200000.0f), FRotator::ZeroRotator, Spawn);
        if (!IsValid(PreviewStage) || !PreviewStage->InitializeApprovedPreview(
                Entry->GenuineCharacterPreviewClass, Session->BoundRulerId, Identity.IdentityId,
                Selected->ActiveVersionId, Selected->ManifestationId,
                bDetailSfwPresentation))
        {
            ReleasePreviewStage();
            AddMessage(Parent, TEXT("Live skeletal 3D preview unavailable."), 15, TextMuted);
            return;
        }
        // Detail view remains live; roster thumbnails alone stay frozen for
        // mobile performance. Source animation/turntable can now advance.
        PreviewStage->SetLiveCapture(true);
        Brush.SetResourceObject(PreviewStage->GetLiveRenderTarget());
        Brush.ImageSize = FVector2D(512.0f, 768.0f);
    }
    else
    {
        const TSoftObjectPtr<UTexture2D>& Artwork =
            bDetailSfwPresentation ? Entry->ApprovedSfwArtwork2D
                                   : Entry->OriginalArtwork2D;
        if (Artwork.IsNull())
        {
            AddMessage(Parent,
                bDetailSfwPresentation
                ? TEXT("Privacy-safe original illustration not yet supplied.")
                : TEXT("Original 2D artwork not yet supplied."), 15, TextMuted);
            return;
        }
        const auto* ArtGI=GetGameInstance();
        const auto* ArtCore=ArtGI?ArtGI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        UTexture2D* OriginalArt=UOGGate12CharacterVisualCatalog::LoadExactArtwork(*Entry,
            Identity.IdentityId,Selected->ActiveVersionId,bDetailSfwPresentation,
            ArtCore?ArtCore->GetOptionalPackageHost():nullptr,ArtworkLease);
        if (!OriginalArt)
        {
            AddMessage(Parent, TEXT("Original 2D artwork failed to load."), 15, TextMuted);
            return;
        }
        Brush.SetResourceObject(OriginalArt);
        Brush.ImageSize = FVector2D(
            static_cast<float>(OriginalArt->GetSizeX()),
            static_cast<float>(OriginalArt->GetSizeY()));
    }

    // ScaleToFit displays the complete artwork/model without cropping or bars.
    UImage* Image = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass());
    Image->SetBrush(Brush);
    if (ArtworkLease)
    {
        LeasedDetailArtwork=Image;
        DetailArtworkLease=MoveTemp(ArtworkLease);
    }
    if (bThreeDimensional && IsValid(PreviewStage))
    {
        static const TCHAR* UiCutoutPath=TEXT(
            "/Game/UI/Gate10/Materials/M_Gate10_CharacterCaptureAlphaUI."
            "M_Gate10_CharacterCaptureAlphaUI");
        if (UMaterialInterface* Mat=LoadObject<UMaterialInterface>(
            nullptr,UiCutoutPath))
        {
            LivePreviewCutoutMaterial=UMaterialInstanceDynamic::Create(Mat,this);
            LivePreviewCutoutMaterial->SetTextureParameterValue(
                TEXT("LiveScene"),PreviewStage->GetLiveRenderTarget());
            Image->SetBrushFromMaterial(LivePreviewCutoutMaterial);
        }
    }
    UScaleBox* Fit = WidgetTree->ConstructWidget<UScaleBox>(UScaleBox::StaticClass());
    Fit->SetStretch(EStretch::ScaleToFit);
    if (bThreeDimensional && IsValid(PreviewStage))
    {
        auto* Inspection=WidgetTree->ConstructWidget<UOGNativeCharacterInspectionWidget>();
        Inspection->BindPreview(PreviewStage,Image->GetBrush());
        Fit->AddChild(Inspection);
    }
    else Fit->AddChild(Image);
    USizeBox* Height = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
    // Character visuals belong at near-full-page scale in their own
    // detail card, not a 380-unit rotating side panel.
    Height->SetMinDesiredWidth(240.f);
    Height->SetMinDesiredHeight(FMath::Max(280.f,GetCachedGeometry().GetLocalSize().Y*.65f));
    Height->AddChild(Fit);
    Parent->AddChildToVerticalBox(Height);
}

void UOGGate12NativeRulerWidget::BuildCharacterDetail()
{
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Session || !Session->OwnedRoster.IsValidIndex(OpenIdentityIndex))
    {
        OpenIdentityIndex = INDEX_NONE;
        BuildRoster();
        return;
    }
    const FOGRosterIdentityViewModel& Identity = Session->OwnedRoster[OpenIdentityIndex];
    AddAction(Content, TEXT("BACK TO ROSTER"), TEXT("back"));
    AddMessage(Content,
        Identity.DisplayNameKey.IsEmpty()
            ? TEXT("Unnamed character") : Identity.DisplayNameKey,
        24, TextMain);
    AddMessage(Content,
        FString::Printf(TEXT("%d separately owned Manifestations"),
            Identity.ManifestationCount), 17, TextMuted);
    // The 2D/3D switch is PART OF this owned character's visual card.
    // It never appears as a free-floating Characters-page control.
    UBorder* PortraitSurface=WidgetTree->ConstructWidget<UBorder>(
        UBorder::StaticClass(),TEXT("OwnedCharacterFullscreenVisualCard"));
    PortraitSurface->SetBrushColor(FLinearColor(.005f,.004f,.011f,1.f));
    PortraitSurface->SetPadding(FMargin(8.f,10.f));
    UVerticalBox* VisualCardContents=WidgetTree->ConstructWidget<UVerticalBox>(
        UVerticalBox::StaticClass(),TEXT("OwnedCharacterVisualAndLocalControls"));
    PortraitSurface->AddChild(VisualCardContents);
    AddCharacterVisual(VisualCardContents, Identity,
        bPrefer3DCharacterPresentation);
    AddAction(VisualCardContents,
        bPrefer3DCharacterPresentation
            ? TEXT("3D VIEW  /  SELECT 2D")
            : TEXT("2D VIEW  /  SELECT 3D"),
        TEXT("presentation/toggle"));
    auto* Details=WidgetTree->ConstructWidget<UVerticalBox>();
    if (GetCachedGeometry().GetLocalSize().X>GetCachedGeometry().GetLocalSize().Y)
    {
        auto* Columns=WidgetTree->ConstructWidget<UHorizontalBox>();
        Content->AddChildToVerticalBox(Columns);
        auto* VisualSlot=Columns->AddChildToHorizontalBox(PortraitSurface);
        FSlateChildSize VisualSize(ESlateSizeRule::Fill); VisualSize.Value=.46f;
        VisualSlot->SetSize(VisualSize); VisualSlot->SetPadding(FMargin(4,6,16,12));
        auto* DetailSlot=Columns->AddChildToHorizontalBox(Details);
        FSlateChildSize DetailSize(ESlateSizeRule::Fill); DetailSize.Value=.54f;
        DetailSlot->SetSize(DetailSize); DetailSlot->SetPadding(FMargin(4,6,4,12));
    }
    else
    {
        auto* VisualPanel=Content->AddChildToVerticalBox(PortraitSurface);
        VisualPanel->SetPadding(FMargin(4,6,4,12));
        VisualPanel->SetHorizontalAlignment(HAlign_Fill);
        Content->AddChildToVerticalBox(Details);
    }
    const FOGRosterManifestationViewModel* Selected =
        Identity.Manifestations.FindByPredicate(
            [&Identity](const FOGRosterManifestationViewModel& M)
            {
                return M.ManifestationId == Identity.SelectedManifestationId;
            });
    if (Selected) BuildCharacterSections(Details,Identity,*Selected);
    else
    {
        AddMessage(Details,TEXT("Select a Manifestation to view its abilities and development."),18,TextMuted);
        for (int32 Index=0;Index<Identity.Manifestations.Num();++Index)
        {
            const auto& Copy=Identity.Manifestations[Index];
            const FString Name=Copy.BuildLabel.IsEmpty()?FString::Printf(TEXT("Manifestation %d"),Index+1):Copy.BuildLabel;
            AddAction(Details,Copy.bLocked?TEXT("UNLOCK ")+Name:TEXT("SELECT ")+Name,
                Copy.bLocked?TEXT("character/lock/")+Copy.ManifestationId.ToString():FString::Printf(TEXT("select/%d"),Index));
        }
    }
    if (VisualCatalog && Selected)
    {
        const FOGGate12CharacterVisualEntry* Art =
            VisualCatalog->FindExact(Identity.IdentityId,
                Selected->ActiveVersionId,GetVisualPackageHost());
        if (Art && !Art->WardrobeStateJsonField.IsNone() &&
            !Art->ApprovedWardrobeChoices.IsEmpty())
        {
            AddMessage(VisualCardContents, TEXT("WARDROBE"), 18, Gate12RulerGold);
            for (int32 Index = 0; Index < Art->ApprovedWardrobeChoices.Num(); ++Index)
                AddAction(VisualCardContents, UOGNativeUiContentDefinition::LabelOr(TEXT("appearance"),
                    FOGContentId(Art->ApprovedWardrobeChoices[Index].ToString()),
                    FText::FromString(Art->ApprovedWardrobeChoices[Index].ToString().Replace(TEXT("_"),TEXT(" ")))).ToString(),
                    FString::Printf(TEXT("wardrobe/%d"), Index),
                    !Selected->bLocked);
        }
    }
    AddMessage(VisualCardContents,
        TEXT("Choose an appearance for this Manifestation. Privacy presentation can be changed in Settings."),
        15, TextMuted);
}

void UOGGate12NativeRulerWidget::InvokeAction(const FString& Action)
{
    SavePageScroll();
    if (HandleRosterControl(Action) || HandleManifestationManagement(Action) || HandleCharacterSectionAction(Action)) return;
    PlayerActionContext = Action==TEXT("world") ? FName(TEXT("world")) :
        Action.StartsWith(TEXT("wardrobe/"))||Action.StartsWith(TEXT("presentation/")) ? FName(TEXT("appearance")) :
        Action.StartsWith(TEXT("package/")) ? FName(TEXT("content")) : FName(TEXT("action"));
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Session)
    {
        ResetInventoryUi();
        ResetCharacterDevelopment();
        LastUiError = TEXT("Canonical Ruler service not loaded.");
        BuildCurrentPage();
        return;
    }

    if (Action.StartsWith(TEXT("package/")))
    {
        HandleContentPackageAction(Action,*Session);
        return;
    }
    if (Action.StartsWith(TEXT("formation/")))
    {
        HandleTurnFormationAction(Action, *Session);
        return;
    }
    if (Action.StartsWith(TEXT("nav/"))) ResetTurnFormationEditor();
    if (Action.StartsWith(TEXT("gathering/")))
    {
        HandleGatheringAction(Action,*Session);
        return;
    }
    if (Action.StartsWith(TEXT("diplomacy/")))
    {
        HandleDiplomacyAction(Action,*Session);
        return;
    }
    if (Action.StartsWith(TEXT("project-orders/")))
    {
        HandleTerritoryProjectAction(Action, *Session);
        return;
    }
    if (Action.StartsWith(TEXT("gacha")))
    {
        ClearDevelopmentReview(); ResetInventoryUi(); ResetNarrativePage();
        HandleGachaAction(Action,*Session); return;
    }
    ResetGachaUi();
    if (Action.StartsWith(TEXT("narrative/")))
    {
        ClearDevelopmentReview();
        ResetInventoryUi();
        HandleNarrativeAction(Action);
        return;
    }
    ResetNarrativePage();
    if (UOGNarrativeSessionSubsystem* Narrative = GI->GetSubsystem<UOGNarrativeSessionSubsystem>()) Narrative->CloseSubject();
    if (Action.StartsWith(TEXT("inventory/")))
    {
        ClearDevelopmentReview();
        DevelopmentFeedback.Reset();
        DevelopmentRefreshWarning.Reset();
        HandleInventoryAction(Action, *Session);
        return;
    }
    ResetInventoryUi();
    if (Action.StartsWith(TEXT("development/")))
    {
        HandleDevelopmentAction(Action, *Session);
        return;
    }
    // Includes all navigation, copy selection, wardrobe and world transitions.
    ClearDevelopmentReview();
    DevelopmentFeedback.Reset();
    DevelopmentRefreshWarning.Reset();
    bDevelopmentFeedbackError = false;

    FString Error;
    if (Action == TEXT("restore-ruler"))
    {
        if (!Session->TryRestoreLocalRuler(Error))
            LastUiError = Error.IsEmpty()
                ? TEXT("No saved local Ruler is available in this world.")
                : Error;
        else
            LastUiError.Reset();
        RefreshFromCanonical();
        return;
    }
    if (Action == TEXT("create-ruler"))
    {
        if (!Session->CreateLocalRuler(Error))
            LastUiError = Error;
        else
            LastUiError.Reset();
        RefreshFromCanonical();
        return;
    }
    if (Action == TEXT("presentation/toggle"))
    {
        if (!Session->IsBoundToStoredRuler() ||
            !Session->OwnedRoster.IsValidIndex(OpenIdentityIndex))
            Error = TEXT("Select an actually owned character before changing presentation.");
        else
        {
            const FOGRosterIdentityViewModel& Identity =
                Session->OwnedRoster[OpenIdentityIndex];
            const FOGRosterManifestationViewModel* Owned =
                Identity.Manifestations.FindByPredicate(
                    [&Identity](const FOGRosterManifestationViewModel& M)
                    {
                        return M.ManifestationId == Identity.SelectedManifestationId;
                    });
            if (!Owned || Owned->bLocked)
                Error = TEXT("A verified unlocked Manifestation is required.");
            else
            {
                const bool bNext = !bPrefer3DCharacterPresentation;
                if (FOGGate12CharacterPresentationPreferences::Save(
                    FOGPlayerProfileSettingsService::DefaultProfilePath(),
                    Session->BoundRulerId, Identity.IdentityId,
                    Owned->ManifestationId, bNext, Error))
                    bPrefer3DCharacterPresentation = bNext;
            }
        }
    }
#if !UE_BUILD_SHIPPING
    else if (Action == TEXT("qa/open") ||
             Action == TEXT("qa/close"))
    {
        // A diagnostic viewer is not a Manifestation or canonical owner.
        bDevelopmentQaViewerOpen = (Action == TEXT("qa/open"));
    }
#endif
    else if (Action == TEXT("select-ruler"))
    {
        if (Session->SelectRulerForWorld(Error))
        {
            OpenIdentityIndex = INDEX_NONE;
            OpenIdentityStableId = FOGContentId();
            bPrefer3DCharacterPresentation = false;
            ReleasePreviewStage();
        }
    }
    else if (Action == TEXT("roster/sort"))
    {
        RosterSortMode = (RosterSortMode + 1) % 3;
    }
    else if (Action.StartsWith(TEXT("map/")))
    {
        if (TerritoryMapWidget)
        {
            if (Action == TEXT("map/zoom-in")) TerritoryMapWidget->StepZoom(1.3f);
            else if (Action == TEXT("map/zoom-out")) TerritoryMapWidget->StepZoom(1.f/1.3f);
            else if (Action == TEXT("map/center")) TerritoryMapWidget->RecenterView();
        }
        return;
    }
    else if (Action.StartsWith(TEXT("territory/")))
    {
        const int32 Index = FCString::Atoi(*Action.Mid(10));
        if (Session->TerritoryProjection.Territories.IsValidIndex(Index))
            SelectedTerritoryId =
                Session->TerritoryProjection.Territories[Index].TerritoryId;
    }
    else if (Action.StartsWith(TEXT("overlay/")))
    {
        const int32 Index = FCString::Atoi(*Action.Mid(8));
        if (Session->TerritoryProjection.AnalyticalOverlays.IsValidIndex(Index))
            SelectedTerritoryOverlayIndex = Index;
    }
    else if (Action.StartsWith(TEXT("wardrobe/")))
    {
        const int32 Index = FCString::Atoi(*Action.Mid(9));
        if (VisualCatalog && Session->OwnedRoster.IsValidIndex(OpenIdentityIndex))
        {
            const FOGRosterIdentityViewModel& Identity =
                Session->OwnedRoster[OpenIdentityIndex];
            const FOGRosterManifestationViewModel* Selected =
                Identity.Manifestations.FindByPredicate(
                    [&Identity](const FOGRosterManifestationViewModel& M)
                    {
                        return M.ManifestationId == Identity.SelectedManifestationId;
                    });
            if (Selected)
            {
                const FOGGate12CharacterVisualEntry* Art =
                    VisualCatalog->FindExact(Identity.IdentityId,
                        Selected->ActiveVersionId,GetVisualPackageHost());
                if (Art && Art->ApprovedWardrobeChoices.IsValidIndex(Index))
                    Session->SelectOwnedWardrobeChoice(
                        Identity.IdentityId, Selected->ManifestationId,
                        VisualCatalog, Art->ApprovedWardrobeChoices[Index], Error);
                else Error = TEXT("Unrecognized wardrobe choice.");
            }
            else Error = TEXT("No verified selected Manifestation.");
        }
        else Error = TEXT("A verified character visual catalog is required.");
    }
    else if (Action.StartsWith(TEXT("report/ack/")) || Action.StartsWith(TEXT("report/analysis/")))
    {
        const bool bRead = Action.StartsWith(TEXT("report/ack/"));
        const FString Prefix = bRead ? TEXT("report/ack/") : TEXT("report/analysis/");
        FGuid Guid;
        if (FGuid::Parse(Action.Mid(Prefix.Len()), Guid))
        {
            const FOGEntityId Id(Guid);
            if (bRead) Session->AcknowledgeOwnedReport(Id, Error);
            else if (Session->ReportProjection.ContainsByPredicate([&](const auto& Report)
                { return Report.ReportId == Id && Report.OwnerEntityId == Session->BoundRulerId; }))
            {
                ExpandedReportOwner = Session->BoundRulerId;
                ExpandedReportId = ExpandedReportId == Id ? FOGEntityId() : Id;
            }
        }
    }
    else if (Action == TEXT("records/back"))
    {
        RecordsSection = -1;
        ClearContentPackageReview();
        VisibleContentPackages.Reset(); ContentPackageFeedback.Reset();
    }
    else if (Action == TEXT("records/packages"))
    {
        RecordsSection=4;
        ClearContentPackageReview();
        VisibleContentPackages.Reset(); ContentPackageFeedback.Reset();
    }
    else if (Action.StartsWith(TEXT("records/")))
    {
        const int32 Index = FCString::Atoi(*Action.Mid(8));
        if (Index < 0 || Index >= 4) return;
        RecordsSection = Index;
    }
    else if (Action.StartsWith(TEXT("nav/")))
    {
        const int32 Index = FCString::Atoi(*Action.Mid(4));
        if (Index < 0 || Index >= 5) return;
        OpenIdentityIndex = INDEX_NONE;
        OpenIdentityStableId = FOGContentId();
        RecordsSection = -1;
        bGachaRatesExpanded = false;
        bGachaHistoryExpanded = false;
        bGachaResultsExpanded = false;
        Session->Navigate(static_cast<EOGRulerPrimaryDestination>(Index), Error);
        if (Error.IsEmpty() && Index == 2 && GetOwningPlayer())
        {
            if (AOGWorldPresentationHud* Hud =
                Cast<AOGWorldPresentationHud>(GetOwningPlayer()->GetHUD()))
            {
                FString BannerError;
                Hud->LoadInstalledGachaBannerForRuler(BannerError);
                // No catalog is the legitimate empty state, not a reason to
                // block Ruler navigation or invent a featured banner.
            }
        }
    }
    else if (Action.StartsWith(TEXT("identity/")))
    {
        const int32 Index = FCString::Atoi(*Action.Mid(9));
        if (Session->OwnedRoster.IsValidIndex(Index))
        {
            OpenIdentityIndex = Index;
            OpenIdentityStableId = Session->OwnedRoster[Index].IdentityId;
            LoadSelectedPresentationPreference(Session, Error);
        }
    }
    else if (Action.StartsWith(TEXT("select/")))
    {
        const int32 Index = FCString::Atoi(*Action.Mid(7));
        if (Session->OwnedRoster.IsValidIndex(OpenIdentityIndex))
        {
            const FOGRosterIdentityViewModel& Identity = Session->OwnedRoster[OpenIdentityIndex];
            if (Identity.Manifestations.IsValidIndex(Index) &&
                Session->SelectOwnedManifestation(Identity.IdentityId,
                    Identity.Manifestations[Index].ManifestationId, Error))
                LoadSelectedPresentationPreference(Session, Error);
        }
    }
    else if (Action == TEXT("back"))
    {
        OpenIdentityIndex = INDEX_NONE;
        OpenIdentityStableId = FOGContentId();
    }
    else if (Action == TEXT("interaction/open"))
    {
        auto* Hud = GetOwningPlayer() ? Cast<AOGWorldPresentationHud>(GetOwningPlayer()->GetHUD()) : nullptr;
        if (Hud && Hud->ShowNativeInteractionSurface(Error)) return;
        if (!Hud) Error = TEXT("World interaction presentation is unavailable.");
    }
    else if (Action == TEXT("world"))
    {
        auto* Hud = GetOwningPlayer() ? Cast<AOGWorldPresentationHud>(GetOwningPlayer()->GetHUD()) : nullptr;
        if (Hud && Hud->HasRetainedOwnedEncounter())
        {
            if (Hud->ResumeRetainedOwnedEncounter(Error)) return;
        }
        else
        {
            // A verified local Ruler can explore the world using the existing
            // prototype Pawn even before acquiring any character. Requiring an
            // owned Manifestation here made the visible ENTER WORLD button inert
            // in new empty worlds, although the legacy Canvas path worked.
            // If a real owned Manifestation IS selected, fail closed unless its
            // exact approved class/version binding is available.
            bool bApprovedWorldPawn = !Session->SelectedManifestationId.IsValid();
            TUniquePtr<FOGDefinitionConsumerLease> ApprovedWorldLease;
            if (!bApprovedWorldPawn)
            {
                TSubclassOf<AOGWorldPrototypeCharacter> ApprovedPlayable;
                FOGContentId ApprovedVersion;
                bApprovedWorldPawn = Session->ResolveSelectedOwnedWorldPawn(
                    VisualCatalog, ApprovedPlayable, ApprovedVersion, ApprovedWorldLease, Error) &&
                    ApprovedPlayable != nullptr;
            }
            if (bApprovedWorldPawn && Session->EnterWorld(Error))
            {
                OnWorldPresentationRequested.Broadcast();
                return;
            }
            if (!bApprovedWorldPawn && Error.IsEmpty())
                Error = TEXT("Selected character has no approved World actor.");
        }
    }

    LastUiError = Error;
    if (Error.IsEmpty()) RefreshFromCanonical();
    else BuildCurrentPage();
}
