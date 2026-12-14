#include "UI/OGGate12NativeRulerWidget.h"
#include "Misc/CoreDelegates.h"
#include "Content/OGDefinitionLibrary.h"
#include "UI/OGReportPresentation.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGNativePresentationBackdrop.h"
#include "UI/OGNativeCharacterInspectionWidget.h"
#include "Misc/ScopeExit.h"
#include "Persistence/OGWorldStore.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include "Gacha/OGSharedGachaBannerDefinition.h"
#include "Narrative/OGNarrativeSessionSubsystem.h"

#include "Blueprint/WidgetTree.h"
#include "UI/OGGate12CharacterVisualCatalog.h"
#include "UI/OGGate12ExploredMapWidget.h"
#include "UI/OGGate12GothicChromeWidget.h"
#include "GameFramework/PlayerController.h"
#include "UI/OGGate12CharacterPreviewStage.h"
#include "Characters/OGCharacterAppearanceComponent.h"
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
#include "Components/WrapBox.h"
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

FString WardrobeAction(const FOGEntityId& Copy,const FOGContentId& Version,FName Choice)
{
    return TEXT("wardrobe/")+Copy.ToString()+TEXT("|")+Version.ToString()+TEXT("|")+Choice.ToString();
}

// Display the saved choice, never merely the first row in a replacement
// catalogue. A prior form's unsupported outfit can still be replaced.
bool ReadSavedWardrobe(UOGGameCoreSubsystem* Core,const FOGEntityId& Copy,FName Field,FString& Out)
{
    Out.Reset();
    auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    bool bFound=false;
    FString Error;
    FOGManifestationPresentationStateRecord Record;
    if (!Store || !Store->IsOpen() || Store->IsWriteTransactionActive() ||
        !Store->TryReadManifestationPresentationState(Copy,bFound,Record,Error)) return false;
    if (!bFound) return true;
    if (Record.ManifestationId!=Copy || Record.UpdatedWorldTick<0 || Record.UpdatedWorldTick>Core->GetCanonicalWorldTick())
        return false;
    if (Record.OutfitStateJson.IsEmpty()) return true;
    TSharedPtr<FJsonObject> Outfit;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Record.OutfitStateJson),Outfit) || !Outfit.IsValid())
        return false;
    if (Outfit->HasField(Field.ToString())) Outfit->TryGetStringField(Field.ToString(),Out);
    return true;
}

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
    if (!IsValid(RulerWidget) || !RulerWidget->AcceptsActionFrom(*this)) return;
    TGuardValue<bool> Dispatch(RulerWidget->bDispatchingRulerTap,true);
    if (RulerWidget->CurrentPageKey!=RulerWidget->NavigationKey())
    {
        RulerWidget->PlayerActionContext=TEXT("selection-changed");
        RulerWidget->LastUiError=TEXT("The displayed Ruler page changed before input was received.");
        RulerWidget->BuildCurrentPage();
        return;
    }
    RulerWidget->InvokeAction(ActionId);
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
    FOGPlayerProfileSettingsService::OnSettingsChanged().Remove(VisualProfileHandle);
    VisualProfileHandle=FOGPlayerProfileSettingsService::OnSettingsChanged().AddWeakLambda(this,
        [this](const FOGPlayerProfileSettings& Profile)
        {
            const auto Changed=[&](const FPresentedCharacter& Target)
            { return Target.Copy.IsValid() && Target.bSafe!=Profile.bSfwPresentation; };
            if (!Changed(FrozenVisual) && !Changed(MainVisual) && !RosterVisuals.ContainsByPredicate(Changed)) return;
            // Withdraw immediately, before the next Slate paint.
            ReleaseFrozenSceneArtwork();
            ReleasePreviewStage();
            bRefreshCharacterPrivacy=true;
        });
    if (!TechniqueBackgroundHandle.IsValid())
        TechniqueBackgroundHandle=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(
            this,&UOGGate12NativeRulerWidget::InterruptTechniqueReview);
    if (!VersionBackgroundHandle.IsValid())
        VersionBackgroundHandle=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(
            this,&UOGGate12NativeRulerWidget::InterruptVersionReview);
    if (!ExperienceBackgroundHandle.IsValid())
        ExperienceBackgroundHandle=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(
            this,&UOGGate12NativeRulerWidget::InterruptDirectedDevelopment);
    if (UOGGameCoreSubsystem* Core = GetGameInstance()
            ? GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr)
    {
        Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::InvalidateRulerNavigation);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ResetGachaUi);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ReleaseFrozenSceneArtwork);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ReleasePreviewStage);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ResetDiplomacy);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ResetGathering);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ResetTurnFormationEditor);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ResetContentPackages);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ResetTerritoryStrategy);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&UOGGate12NativeRulerWidget::ResetNativeRecords);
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
    if (auto* Player=GetOwningPlayer()) SetUserFocus(Player);
}

void UOGGate12NativeRulerWidget::NativeDestruct()
{
    bAcceptsRulerInput=false;
    FOGPlayerProfileSettingsService::OnSettingsChanged().Remove(VisualProfileHandle);
    VisualProfileHandle.Reset();
    bRefreshCharacterPrivacy=false;
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(TechniqueBackgroundHandle);
    TechniqueBackgroundHandle.Reset();
    ResetTechniqueReview();
    CharacterSkillIndex.Reset();
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(VersionBackgroundHandle);
    VersionBackgroundHandle.Reset();
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(ExperienceBackgroundHandle);
    ExperienceBackgroundHandle.Reset();
    ResetVersionChoices();
    SavePageScroll();
    CurrentPageKey.Reset();
    ResetTerritoryProjectOrders();
    ResetTurnFormationEditor();
    ResetGachaUi();
    ResetNarrativePage();
    ResetInventoryUi();
    ResetDiplomacy();
    ResetGathering();
    ResetCharacterDevelopment();
    ResetContentPackages();
    ResetTerritoryStrategy();
    ResetNativeRecords();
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
    if (bTechniqueInterrupted && !bApplyingTechniques)
    {
        bTechniqueInterrupted=false;
        BuildCurrentPage();
    }
    if (bVersionInterrupted && !bChangingVersion)
    {
        bVersionInterrupted=false;
        BuildCurrentPage();
    }
    if (bRestorePageScroll && PageScroll)
    {
        if (PageSectionAnchor.IsValid() && !PageScrollOffsets.Contains(CurrentPageKey))
            PageScroll->ScrollWidgetIntoView(PageSectionAnchor.Get(),false,EDescendantScrollDestination::TopOrLeft,12.f);
        else PageScroll->SetScrollOffset(PageScrollOffsets.FindRef(CurrentPageKey));
        bRestorePageScroll = false;
    }
    if (CharacterSkillRows && CharacterSkillSearchDelay>0.f && !TechniqueSheet)
    {
        CharacterSkillSearchDelay=FMath::Max(0.f,CharacterSkillSearchDelay-InDeltaTime);
        if (CharacterSkillSearchDelay==0.f)
        {
            BuildCharacterSkillRows();
            CurrentPageKey=NavigationKey();
        }
    }
    SynchronizeGachaUi();
    RestoreNativeRecordFocus();
    if (bGatheringOpen && bGatheringRefresh && !bGatheringBusy)
    {
        bGatheringRefresh=false;
        BuildCurrentPage();
    }
    const UGameInstance* GI = GetGameInstance();
    const UOGGate12RulerSessionSubsystem* Session =
        GI ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    CheckCharacterVisuals(Session);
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
    else if (ContentDeliveryApplication || ContentDeliverySet || ContentStorage || ContentRepair) SuspendContentDeliveryReview();
    const bool bTerritoryContextChanged=TerritoryStrategyRuler.IsValid() && (!Session || !Session->IsBoundToStoredRuler() ||
        Session->BoundRulerId!=TerritoryStrategyRuler);
    if (bTerritoryContextChanged) ResetTerritoryStrategy();
    const bool bRecordsContextChanged=NativeRecordsRuler.IsValid() && (!Session || !Session->IsBoundToStoredRuler() ||
        Session->BoundRulerId!=NativeRecordsRuler);
    if (bRecordsContextChanged) ResetNativeRecords();
    const bool bInventoryContextChanged = SynchronizeInventoryContext(Session);
    const bool bNarrativeContextChanged = NarrativePageRulerId.IsValid() &&
        (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId != NarrativePageRulerId);
    if (bNarrativeContextChanged) ResetNarrativePage();
    if (SynchronizeDevelopmentContext(Session) || bInventoryContextChanged || bNarrativeContextChanged || bTerritoryContextChanged || bRecordsContextChanged)
        BuildCurrentPage();
    if (!bTurnFormationOpen && !bInventoryOpen && RosterGrid && Content && Session &&
        Session->CurrentDestination==EOGRulerPrimaryDestination::Characters && OpenIdentityIndex==INDEX_NONE)
    {
        const float Width=Content->GetCachedGeometry().GetLocalSize().X;
        const bool bSearching=RosterSearchDelay>0.f;
        if (bSearching) RosterSearchDelay=FMath::Max(0.f,RosterSearchDelay-InDeltaTime);
        if (RosterSearchDelay==0.f && (bSearching || (Width>200.f && FMath::Abs(Width-LastRosterLayoutWidth)>4.f)))
        {
            RebuildRosterGrid();
            CurrentPageKey=NavigationKey();
            if (auto* Style=UOGReactiveUiSubsystem::Find(this)) Style->TrackTree(this);
        }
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
    RosterVisuals.Reset();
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
    MainVisual={};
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
    FrozenVisual={};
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
                [Session](const FOGRosterManifestationViewModel& Candidate)
                { return Candidate.ManifestationId==Session->SelectedManifestationId; });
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
        auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        FPresentedCharacter Witness{Session->BoundRulerId,{},Owned->ManifestationId,
            Identity.IdentityId,Owned->ActiveVersionId,TEXT("Lobby"),false,Profile.bSfwPresentation};
        if (!Witness.Check(Core)) return;
        TUniquePtr<FOGDefinitionConsumerLease> Lease;
        auto* Texture=UOGGate12CharacterVisualCatalog::LoadExactArtwork(*Approved,Witness.Identity,
            Witness.Version,Witness.bSafe,Core->GetOptionalPackageHost(),Lease);
        if (!Texture || !Witness.Check(Core) || Session->BoundRulerId!=Witness.Ruler ||
            Session->SelectedManifestationId!=Witness.Copy) return;
        FrozenVisual=Witness;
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
    const auto* NavigationSession=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const bool bCanNavigate=NavigationSession && NavigationSession->IsBoundToStoredRuler();
    NavigationBar->SetVisibility(bCanNavigate?ESlateVisibility::SelfHitTestInvisible:ESlateVisibility::Collapsed);
    if (!bCanNavigate) return;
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
    ResetTechniqueReview();
    ResetVersionChoices();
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
    ClearTerritoryStrategyReview();
    GatheringRequest={}; PendingGathering={};
    GatheringRecallOrder={}; GatheringRecallRevision=-1;
    DiplomacyRequest={}; PendingDiplomacy={};
    if (SourceRecordAction.IsEmpty()) ResetNativeRecordPage();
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
            PlayerActionContext=TEXT("recovery");
            if (!Session->TryRestoreLocalRuler(Error) && Error.IsEmpty()) LastUiError.Reset();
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
    // Rebuilding a focused button must not strand Android Back on a detached
    // child. Don't steal focus from an independently mounted modal, either.
    const bool bOwnedChildFocus=HasFocusedDescendants();
    bAcceptsRulerInput=false;
    PageSectionAnchor.Reset();
    ON_SCOPE_EXIT
    {
        // A rebind can discard an unavailable copy, territory or journal entry.
        // Store the page actually rendered, not the pre-refresh selection.
        CurrentPageKey=NavigationKey();
        if (NavigationBar) NavigationBar->SetIsEnabled(!TechniqueSheet.IsValid());
        bRestorePageScroll=true;
        bAcceptsRulerInput=true;
        if (bOwnedChildFocus && IsInViewport())
            if (auto* Player=GetOwningPlayer()) SetUserFocus(Player);
    };
    if (HomeScene) HomeScene->SetPresentationActive(false);
    HomeScene = nullptr;
    HomeSceneBounds = nullptr;
    ManifestationLabelEditor = nullptr;
    DisplayedDetailManifestation={};
    DisplayedDetailVersion={};
    DisplayedAppearanceRevision=-1;
    DisplayedVersions.Reset();
    DisplayedVersionNames.Reset();
    ManagementIdentity = FOGContentId();
    ManagementManifestation = FOGEntityId();
    CharacterSkillRows = nullptr;
    CharacterSkillSummary = nullptr;
    CharacterSkillSearchField.Reset();
    CharacterSkillIndex.Reset();
    CharacterSkillSearchDelay=0.f;
    ContentPackageRows.Reset();
    ContentPackageSummary.Reset();
    NativeRecordRows.Reset();
    NativeRecordSearchWidget.Reset();
    RosterGrid = nullptr;
    RosterDisplayedCopies.Reset();
    RosterSearchDelay=0.f;
    RosterSearchField.Reset(); RosterPagesAbove.Reset(); RosterPagesBelow.Reset(); RosterResultCount.Reset();
    SaveTerritoryMapView();
    TerritoryHoldingRows.Reset();
    TerritoryMapWidget = nullptr;
    FullPageEmptyCharactersStage = nullptr;
    LastCharactersViewportHeight = 0.f;
    Content->ClearChildren();
    // Every full rebuild replaces the visual card. Do not retain an offscreen
    // capture while managing equipment or following a link from an inspection.
    ReleasePreviewStage();
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (Session && OpenIdentityStableId.IsValid())
    {
        OpenIdentityIndex = Session->OwnedRoster.IndexOfByPredicate([&](const auto& I){return I.IdentityId==OpenIdentityStableId;});
        if (OpenIdentityIndex==INDEX_NONE) { OpenIdentityStableId={}; InspectedManifestation={}; }
        else if (InspectedManifestation.IsValid() && !Session->OwnedRoster[OpenIdentityIndex].Manifestations.ContainsByPredicate(
            [&](const auto& Row){return Row.ManifestationId==InspectedManifestation;}))
        {
            // Do not substitute the next owned copy when this one has left the roster.
            InspectedManifestation={}; OpenIdentityStableId={}; OpenIdentityIndex=INDEX_NONE;
            PlayerActionContext=TEXT("selection-changed");
            LastUiError=TEXT("The inspected Manifestation is no longer in the roster.");
        }
    }
    SynchronizeDevelopmentContext(Session);
    SynchronizeInventoryContext(Session);
    if (!Session || !Session->IsBoundToStoredRuler() || Session->CurrentDestination!=EOGRulerPrimaryDestination::Characters ||
        !Session->OwnedRoster.IsValidIndex(OpenIdentityIndex) || CharacterSection!=1 || bInventoryOpen || bTurnFormationOpen)
        ResetTechniqueReview();
    if (!Session || !Session->IsBoundToStoredRuler() || Session->CurrentDestination!=EOGRulerPrimaryDestination::Characters ||
        !Session->OwnedRoster.IsValidIndex(OpenIdentityIndex) || CharacterSection!=4 || bInventoryOpen || bTurnFormationOpen)
        ResetVersionChoices();
    if (!Session || !Session->IsBoundToStoredRuler() ||
        Session->CurrentDestination != EOGRulerPrimaryDestination::Territory)
    {
        ResetTerritoryProjectOrders();
        ResetDiplomacy();
        ResetGathering();
        ClearTerritoryStrategyReview();
    }
    RefreshFrozenScene(Session ? Session->CurrentDestination
                              : EOGRulerPrimaryDestination::Home);

    if (!Session || !Session->IsBoundToStoredRuler())
    {
        AddMessage(Content, TEXT("YOUR WORLD AWAITS"), 25, Gate12RulerGold);
        if (!Session)
        {
            AddMessage(Content,TEXT("Your world is not ready. Try opening it again."),18,TextMuted);
            AddAction(Content,TEXT("TRY AGAIN"),TEXT("refresh-session"));
        }
        else
        {
            if (!LastUiError.IsEmpty())
                AddMessage(Content,FOGNativeUiStyle::ActionFailure(PlayerActionContext,LastUiError).ToString(),18,TextMuted);
            else AddMessage(Content,TEXT("Continue your existing journey or create your Ruler to begin."),18,TextMuted);
            AddAction(Content,TEXT("CONTINUE YOUR JOURNEY"),TEXT("restore-ruler"));
            AddAction(Content,TEXT("CREATE YOUR RULER"),TEXT("create-ruler"));
        }
        AddAction(Content,TEXT("BACKUPS & RECOVERY"),TEXT("records/recovery"));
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
        AddCharacterVisual(Character,*LobbyIdentity,ThreeDimensional,Session->SelectedManifestationId,TEXT("Lobby"));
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
    auto* Field=RosterSearchField.Get();
    if (!Field || !RosterGrid || !AcceptsActionFrom(*Field) || !Field->GetText().EqualTo(NewText)) return;
    if (RosterSearchQuery==NewText.ToString()) return;
    RosterSearchQuery=NewText.ToString();
    RosterPage=0;
    ++RosterQueryRevision;
    CurrentPageKey=NavigationKey();
    // Disarm old cards immediately. A quiet interval coalesces IME edits
    // without remounting the input field or acquiring a model per keystroke.
    RosterSearchDelay=.16f;
    RosterGrid->SetIsEnabled(false);
    if (auto* Upper=RosterPagesAbove.Get()) Upper->SetIsEnabled(false);
    if (auto* Lower=RosterPagesBelow.Get()) Lower->SetIsEnabled(false);
    if (auto* Status=RosterResultCount.Get())
        Status->SetText(NSLOCTEXT("NoWorld","RosterSearching","Searching…"));
}

void UOGGate12NativeRulerWidget::BuildRoster()
{
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Session || !Session->IsBoundToStoredRuler()) { ResetRosterView(); return; }
    if (RosterViewRuler!=Session->BoundRulerId)
    {
        ResetRosterView();
        RosterViewRuler=Session->BoundRulerId;
    }
    // The protagonist never counts as a Manifestation. Keep the roster
    // tools within reach without stacking three full-width rows over art.
    auto* RulerTools=WidgetTree->ConstructWidget<UWrapBox>();
    RulerTools->SetExplicitWrapSize(false);
    Content->AddChildToVerticalBox(RulerTools)->SetPadding(FMargin(0.f,0.f,0.f,7.f));
    AddCompactAction(RulerTools,TEXT("Control the Ruler"),TEXT("select-ruler"));
    AddCompactAction(RulerTools,TEXT("Formations"),TEXT("formation/open"));
    AddCompactAction(RulerTools,TEXT("Interactions"),TEXT("interaction/open"));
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
    RosterSearchField=Search;
    Search->SetHintText(NSLOCTEXT("NoWorld","RosterSearchHint","Name, build, rank, class, rarity or Fantasm"));
    Search->SetText(FText::FromString(RosterSearchQuery));
    Search->OnTextChanged.AddDynamic(
        this, &UOGGate12NativeRulerWidget::HandleRosterSearchChanged);
    FOGNativeUiStyle::StyleSearch(*Search);
    Content->AddChildToVerticalBox(Search);
    BuildRosterControls();
    auto* Status=WidgetTree->ConstructWidget<UTextBlock>();
    RosterResultCount=Status;
    FOGNativeUiStyle::StyleText(*Status,EOGNativeTextRole::Caption);
    Status->SetAutoWrapText(true);
    Content->AddChildToVerticalBox(Status)->SetPadding(FMargin(6.f,6.f));
    auto* Upper=WidgetTree->ConstructWidget<UWrapBox>();
    Upper->SetExplicitWrapSize(false);
    RosterPagesAbove=Upper;
    Content->AddChildToVerticalBox(Upper);

    RosterGrid = WidgetTree->ConstructWidget<UUniformGridPanel>(
        UUniformGridPanel::StaticClass());
    RosterGrid->SetSlotPadding(FMargin(5.f,7.f));
    UScaleBox* Responsive = WidgetTree->ConstructWidget<UScaleBox>(
        UScaleBox::StaticClass());
    Responsive->SetStretch(EStretch::ScaleToFit);
    Responsive->SetStretchDirection(EStretchDirection::DownOnly);
    Responsive->AddChild(RosterGrid);
    Content->AddChildToVerticalBox(Responsive);
    auto* Lower=WidgetTree->ConstructWidget<UWrapBox>();
    Lower->SetExplicitWrapSize(false);
    RosterPagesBelow=Lower;
    Content->AddChildToVerticalBox(Lower);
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
    LivePreviewCutoutMaterial=PreviewStage->CreatePreviewCutout(this);
    if (!LivePreviewCutoutMaterial)
    {
        ReleasePreviewStage();
        AddMessage(Content,TEXT("The character capture material is unavailable."),16,TextMuted);
        return;
    }
    UImage* Image = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass());
    Image->SetBrushFromMaterial(LivePreviewCutoutMaterial);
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
    if (!RosterGrid) return;
    ReleaseRosterPreviewStages();
    RosterGrid->ClearChildren();
    RosterDisplayedCopies.Reset();
    if (!Session || !Session->IsBoundToStoredRuler() || RosterViewRuler!=Session->BoundRulerId ||
        Session->CurrentDestination!=EOGRulerPrimaryDestination::Characters)
    {
        RosterPage=RosterPageCount=0;
        UpdateRosterPaging(0,0,0);
        return;
    }
    RosterGrid->SetIsEnabled(true);
    const float AvailableWidth=Content?Content->GetCachedGeometry().GetLocalSize().X:0.f;
    LastRosterLayoutWidth=AvailableWidth;
    TArray<int32> VisibleIndices;
    ProjectRosterPage(*Session,VisibleIndices);
    if (VisibleIndices.IsEmpty()) return;
    // Search changes this grid only; the keyboard retains its valid field.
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
    const int32 Columns=RosterColumns==2?2:GetApprovedRosterColumns();
    const float CardWidth=AvailableWidth>200.f?FMath::Max(60.f,(AvailableWidth-(Columns+1)*10.f)/Columns):262.f;
    const float CardHeight=CardWidth/GetApprovedRosterCardRatio();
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
        Button->ActionId = TEXT("identity/")+Identity.IdentityId.ToString();
        Button->OnClicked.AddDynamic(Button, &UOGGate12RulerActionButton::InvokeAction);
        Button->SetTouchMethod(EButtonTouchMethod::PreciseTap);
        FOGNativeUiStyle::SkinButton(*Button);
        const FOGEntityId DisplayedCopy=RosterDisplayedCopies.FindRef(Identity.IdentityId);
        const auto* Selected=Identity.Manifestations.FindByPredicate([&](const auto& Candidate)
            { return Candidate.ManifestationId==DisplayedCopy; });
        if (!Selected) continue;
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
            Caption->SetColorAndOpacity(Color);
            Caption->SetAutoWrapText(false);
            Caption->SetTextOverflowPolicy(ETextOverflowPolicy::Ellipsis);
            Caption->SetJustification(ETextJustify::Center);
            CardBody->AddChildToVerticalBox(Caption)->SetPadding(FMargin(6,3));
            if (Semantic) if (auto* Style=UOGReactiveUiSubsystem::Find(this)) Style->PreserveOriginal(Caption);
        };
        FString Insignia=RarityColors.bKnown?Rarity.ToString():FString();
        if (const auto* Rank=RosterRanks.Find(Selected->RankId))
        {
            if (!Insignia.IsEmpty()) Insignia+=TEXT(" · ");
            Insignia+=Rank->Label.ToString();
        }
        if (!Insignia.IsEmpty()) CardCaption(Insignia,17,RarityColors.bKnown?RarityColors.Badge:TextMain,true);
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
        // SceneColorHDR has inverse alpha. Drawing it as a bare texture
        // erases the character; use the same authored UI cutout as detail.
        UMaterialInstanceDynamic* CardCutout=nullptr;
        auto* VisualCore=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        FPresentedCharacter Card{Session->BoundRulerId,{},Selected->ManifestationId,Identity.IdentityId,
            Selected->ActiveVersionId,TEXT("Roster"),bCard3D,bCardSfwPresentation};
        if (!Card.Check(VisualCore)) Entry=nullptr;
        if (bCard3D && Entry && !Entry->GenuineCharacterPreviewClass.IsNull() && GetWorld())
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
                CardCutout=Stage->CreatePreviewCutout(this);
                if (CardCutout && Stage->GetLiveRenderTarget() && Card.Check(VisualCore))
                {
                    CardTexture=Stage->GetLiveRenderTarget();
                    RosterPreviewStages.Add(Stage);
                }
                else Stage->Destroy();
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
        if (CardTexture && Card.Check(VisualCore))
        {
            RosterVisuals.Add(Card);
            UImage* Portrait = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass());
            FSlateBrush ArtBrush;
            if (CardCutout) ArtBrush.SetResourceObject(CardCutout);
            else ArtBrush.SetResourceObject(CardTexture);
            ArtBrush.ImageSize = CardImageSize;
            Portrait->SetBrush(ArtBrush);
            Portrait->SetVisibility(ESlateVisibility::HitTestInvisible);
            LeasedRosterArtwork.Add(Portrait);
            if (CardArtworkLease) RosterArtworkLeases.Add(MoveTemp(CardArtworkLease));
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
            CardCaption(bCard3D?TEXT("3D unavailable"):TEXT("Art unavailable"),14,TextMuted);
        }
        CardCaption(Identity.DisplayNameKey.IsEmpty()?TEXT("Name unavailable"):Identity.DisplayNameKey,19,TextMain);
        const int32 CopyNumber=Identity.Manifestations.IndexOfByPredicate([&](const auto& Copy)
            { return Copy.ManifestationId==DisplayedCopy; })+1;
        FString CopyCue=FString::Printf(TEXT("Lv. %d"),Selected->Level);
        if (Identity.Manifestations.Num()>1)
            CopyCue+=FString::Printf(TEXT(" · %d/%d"),CopyNumber,Identity.Manifestations.Num());
        if (Selected->bFavorite) CopyCue+=TEXT(" · ★");
        CardCaption(CopyCue,15,TextMuted);
        if (DisplayedCopy!=Identity.SelectedManifestationId)
            CardCaption(Selected->BuildLabel.IsEmpty()?TEXT("Filter match"):TEXT("Match · ")+Selected->BuildLabel,14,Gate12RulerGold);
        else if (!Selected->BuildLabel.IsEmpty()) CardCaption(Selected->BuildLabel,14,TextMuted);
        if (auto* ButtonSlot=Cast<UButtonSlot>(Button->AddChild(CardBody)))
        {
            ButtonSlot->SetPadding(FMargin(2.f,6.f));
            ButtonSlot->SetHorizontalAlignment(HAlign_Fill);
            ButtonSlot->SetVerticalAlignment(VAlign_Fill);
        }
        AngularFrameBase->AddChild(FOGNativeUiStyle::Surface(*WidgetTree,Button,EOGNativeSurface::Hero));
        Fixed->AddChild(AngularFrameBase);
        RosterGrid->AddChildToUniformGrid(Fixed, Position / Columns, Position % Columns);
    }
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
    if (RecordsSection<0)
    {
        AddAction(Content,TEXT("CONTENT LIBRARY"),TEXT("records/packages"));
        AddAction(Content,TEXT("BACKUPS & RECOVERY"),TEXT("records/recovery"));
    }

    // Frozen Gate10 Records: a 2x2 native UMG section board with independent
    // real buttons and a canonical detail panel. The illustrated mockup
    // content is not carried over. Exact black frame/panel geometry is live.
    static const TCHAR* Titles[4] = {
        TEXT("REPORTS"), TEXT("CHRONICLE"), TEXT("CODEX"), TEXT("INTELLIGENCE")
    };
    static const TCHAR* IconMarks[4] = {
        TEXT("✧"), TEXT("♜"), TEXT("◇"), TEXT("◈")
    };
    static const TCHAR* Subtitles[4] = {
        TEXT("WORLD REPORTS"), TEXT("KNOWN HISTORY"),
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
            RealSummary=FString::Printf(TEXT("%d REPORTS"),
                Session->RecordsProjection.ReportCount);
        else if (Index==1)
            RealSummary=TEXT("EXPLORE YOUR HISTORY");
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
    DetailHeight->SetMinDesiredHeight(280.f);
    DetailHeight->AddChild(DetailFrame);
    Content->AddChildToVerticalBox(DetailHeight)
        ->SetPadding(FMargin(7.f,13.f,7.f,10.f));
    AddMessage(Detail, Titles[FMath::Clamp(RecordsSection,0,3)], 20, TextMain);

    if (RecordsSection==2) BuildNarrativeCodex(Detail);
    else BuildNativeRecords(Detail,*Session);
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
            [this,&Identity](const FOGRosterManifestationViewModel& M)
            {
                return M.ManifestationId == ViewedManifestation(Identity);
            });
    if (!Owned || Owned->bLocked) return;

    FOGGate12CharacterPresentationPreferences::Load(
        FOGPlayerProfileSettingsService::DefaultProfilePath(),
        Session->BoundRulerId, Identity.IdentityId,
        Owned->ManifestationId, bPrefer3DCharacterPresentation, OutError);
}

void UOGGate12NativeRulerWidget::AddCharacterVisual(
    UVerticalBox* Parent, const FOGRosterIdentityViewModel& Identity,
    bool bThreeDimensional,FOGEntityId ExactCopy,FName Surface)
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
        AddMessage(Parent, TEXT("Reopen your journey to view this character."), 15, TextMuted);
        return;
    }

    if (!ExactCopy.IsValid() && Surface==TEXT("Inspection")) ExactCopy=ViewedManifestation(Identity);
    const auto* Selected=Identity.Manifestations.FindByPredicate(
        [&](const FOGRosterManifestationViewModel& Item){return Item.ManifestationId==ExactCopy;});
    if (!Selected)
    {
        AddMessage(Parent, TEXT("Select a Manifestation to view its appearance."), 15, TextMuted);
        return;
    }

    const FOGGate12CharacterVisualEntry* Entry =
        VisualCatalog->FindExact(Identity.IdentityId, Selected->ActiveVersionId,GetVisualPackageHost());
    if (!Entry)
    {
        AddMessage(Parent, TEXT("This form’s appearance is unavailable. Check its installed content."), 15, TextMuted);
        return;
    }

    FOGPlayerProfileSettings DetailProfile;
    FString ProfileError;
    if (!FOGPlayerProfileSettingsService::Load(
            FOGPlayerProfileSettingsService::DefaultProfilePath(),
            DetailProfile, ProfileError))
        DetailProfile.bSfwPresentation = true;
    const bool bDetailSfwPresentation = DetailProfile.bSfwPresentation;
    const bool bAlternateAvailable=bThreeDimensional
        ? !(bDetailSfwPresentation?Entry->ApprovedSfwArtwork2D:Entry->OriginalArtwork2D).IsNull()
        : !Entry->GenuineCharacterPreviewClass.IsNull();
    auto* Core=GI->GetSubsystem<UOGGameCoreSubsystem>();
    FPresentedCharacter Pin{Session->BoundRulerId,{},ExactCopy,Identity.IdentityId,Selected->ActiveVersionId,
        Surface,bThreeDimensional,bDetailSfwPresentation};
    const auto Current=[&]()
    {
        return IsValid(Session) && Session->BoundRulerId==Pin.Ruler &&
            (Surface!=TEXT("Lobby") || Session->SelectedManifestationId==Pin.Copy) &&
            !bRefreshCharacterPrivacy && Pin.Check(Core);
    };
    if (!Current()) return;
    MainVisual=Pin;
    const bool bCanSwitch=bAlternateAvailable && !Selected->bLocked &&
        (Surface==TEXT("Lobby") || Surface==TEXT("Inspection"));
    ON_SCOPE_EXIT
    {
        if (Current())
        {
            MainVisual=Pin;
            if (bCanSwitch)
                AddAction(Parent,bThreeDimensional?TEXT("VIEW ILLUSTRATION"):TEXT("VIEW 3D MODEL"),
                    Surface==TEXT("Lobby")?TEXT("presentation/lobby"):TEXT("presentation/toggle"));
        }
    };

    FSlateBrush Brush;
    TUniquePtr<FOGDefinitionConsumerLease> ArtworkLease;
    if (bThreeDimensional)
    {
        if (Entry->GenuineCharacterPreviewClass.IsNull())
        {
            AddMessage(Parent, TEXT("No 3D model is installed for this form."), 15, TextMuted);
            return;
        }
        const auto PreviewClass=Entry->GenuineCharacterPreviewClass;
        FActorSpawnParameters Spawn;
        Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        PreviewStage = GetWorld()->SpawnActor<AOGGate12CharacterPreviewStage>(
            AOGGate12CharacterPreviewStage::StaticClass(),
            FVector(0.0f, 0.0f, -200000.0f), FRotator::ZeroRotator, Spawn);
        if (!IsValid(PreviewStage) || !PreviewStage->InitializeApprovedPreview(
                PreviewClass,Pin.Ruler,Pin.Identity,Pin.Version,Pin.Copy,Pin.bSafe) ||
            !IsValid(PreviewStage) || !Current())
        {
            ReleasePreviewStage();
            AddMessage(Parent, TEXT("This model could not be displayed. Check the outfit and installed content."), 15, TextMuted);
            return;
        }
        // Detail view remains live; roster thumbnails alone stay frozen for
        // mobile performance. Source animation/turntable can now advance.
        PreviewStage->SetLiveCapture(true);
        LivePreviewCutoutMaterial=PreviewStage->CreatePreviewCutout(this);
        if (!LivePreviewCutoutMaterial || !IsValid(PreviewStage) || !Current())
        {
            ReleasePreviewStage();
            AddMessage(Parent,TEXT("This model needs its character capture material."),15,TextMuted);
            return;
        }
        Brush.SetResourceObject(LivePreviewCutoutMaterial);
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
            Pin.Identity,Pin.Version,Pin.bSafe,
            ArtCore?ArtCore->GetOptionalPackageHost():nullptr,ArtworkLease);
        if (!OriginalArt || !Current())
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
    LeasedDetailArtwork=Image;
    DetailArtworkLease=MoveTemp(ArtworkLease);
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
    if (BuildTechniqueEditor(Identity) || BuildVersionReview(Identity)) return;
    AddAction(Content,SourceRecordAction.IsEmpty()?TEXT("BACK TO ROSTER"):TEXT("BACK TO RECORD"),TEXT("back"));
    AddMessage(Content,
        Identity.DisplayNameKey.IsEmpty()
            ? TEXT("Unnamed character") : Identity.DisplayNameKey,
        24, TextMain);
    AddMessage(Content,
        FString::Printf(TEXT("Manifestations: %d"),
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
            [this,&Identity](const FOGRosterManifestationViewModel& M)
            {
                return M.ManifestationId == ViewedManifestation(Identity);
            });
    if (Selected)
    {
        DisplayedDetailManifestation=Selected->ManifestationId;
        DisplayedDetailVersion=Selected->ActiveVersionId;
        BuildCharacterSections(Details,Identity,*Selected);
    }
    else
    {
        AddMessage(Details,TEXT("Select a Manifestation to view its abilities and development."),18,TextMuted);
        for (int32 Index=0;Index<Identity.Manifestations.Num();++Index)
        {
            const auto& Copy=Identity.Manifestations[Index];
            const FString Name=Copy.BuildLabel.IsEmpty()?FString::Printf(TEXT("Manifestation %d"),Index+1):Copy.BuildLabel;
            AddAction(Details,TEXT("INSPECT ")+Name,TEXT("character/inspect/")+Copy.ManifestationId.ToString());
        }
    }
    if (VisualCatalog && Selected && Selected->OwningRulerId==Session->BoundRulerId)
    {
        const FOGGate12CharacterVisualEntry* Art =
            VisualCatalog->FindExact(Identity.IdentityId,
                Selected->ActiveVersionId,GetVisualPackageHost());
        if (Art && !Art->WardrobeStateJsonField.IsNone() &&
            !Art->ApprovedWardrobeChoices.IsEmpty())
        {
            const auto* Library=UOGDefinitionLibrary::Get();
            DisplayedAppearanceRevision=Library?Library->GetRevision():-1;
            AddMessage(VisualCardContents,TEXT("WARDROBE"),18,Gate12RulerGold);
            FString Saved;
            const bool bReadable=ReadSavedWardrobe(GI->GetSubsystem<UOGGameCoreSubsystem>(),
                Selected->ManifestationId,Art->WardrobeStateJsonField,Saved);
            if (!bReadable)
                AddMessage(VisualCardContents,TEXT("The saved outfit could not be read. Reopen this journey before changing it."),16,TextMuted);
            else if (!Saved.IsEmpty() && !Art->ApprovedWardrobeChoices.ContainsByPredicate([&](FName Name)
                { return Name.ToString().Equals(Saved,ESearchCase::CaseSensitive); }))
                AddMessage(VisualCardContents,TEXT("The previous outfit is not available in this form. Choose another below."),16,TextMuted);
            if (Selected->bLocked) AddMessage(VisualCardContents,TEXT("Unlock this Manifestation to change its outfit."),16,TextMuted);
            for (int32 Index=0;Index<Art->ApprovedWardrobeChoices.Num();++Index)
            {
                const FName Choice=Art->ApprovedWardrobeChoices[Index];
                const FString Label=UOGNativeUiContentDefinition::LabelOr(TEXT("appearance"),FOGContentId(Choice.ToString()),
                    FText::FromString(FString::Printf(TEXT("Outfit %d"),Index+1))).ToString();
                if (bReadable && Choice.ToString().Equals(Saved,ESearchCase::CaseSensitive))
                    AddMessage(VisualCardContents,TEXT("Saved outfit  ·  ")+Label,18,Gate12RulerGold);
                else AddAction(VisualCardContents,Label,WardrobeAction(Selected->ManifestationId,Selected->ActiveVersionId,Choice),
                    bReadable && !Selected->bLocked);
            }
            AddMessage(VisualCardContents,TEXT("Changing outfits leaves your privacy settings unchanged."),15,TextMuted);
        }
    }
}

void UOGGate12NativeRulerWidget::InvokeAction(const FString& Action)
{
    if (bChangingVersion || bApplyingTechniques) return;
    SavePageScroll();
    if (HandleTechniqueAction(Action) || HandleVersionAction(Action)) return;
    if (Action==TEXT("refresh-session")) { RefreshFromCanonical(); return; }
    if (HandleRosterControl(Action) || HandleManifestationManagement(Action) || HandleCharacterSectionAction(Action)) return;
    PlayerActionContext = Action==TEXT("world") ? FName(TEXT("world")) :
        Action.StartsWith(TEXT("wardrobe/"))||Action.StartsWith(TEXT("presentation/")) ? FName(TEXT("appearance")) :
        Action.StartsWith(TEXT("package/")) ? FName(TEXT("content")) : FName(TEXT("action"));
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (Action==TEXT("records/recovery"))
    {
        auto* Hud=GetOwningPlayer()?Cast<AOGWorldPresentationHud>(GetOwningPlayer()->GetHUD()):nullptr;
        if (Hud && Hud->ShowNativeRecoveryFromRuler()) return;
        PlayerActionContext=TEXT("recovery");
        LastUiError=TEXT("The World recovery presentation is unavailable.");
        BuildCurrentPage();
        return;
    }
    if (!Session)
    {
        ResetInventoryUi();
        ResetCharacterDevelopment();
        LastUiError = TEXT("Canonical Ruler service not loaded.");
        BuildCurrentPage();
        return;
    }

    if (Action==TEXT("record-return") || (Action==TEXT("back") && !SourceRecordAction.IsEmpty()))
    {
        if (ReturnToSourceRecord(*Session) || Action==TEXT("record-return")) return;
    }
    if (Action.StartsWith(TEXT("record-view/")))
    {
        PlayerActionContext=TEXT("records");
        HandleNativeRecordAction(Action,*Session);
        return;
    }
    if (Action.StartsWith(TEXT("strategy/")))
    {
        PlayerActionContext=TEXT("strategy");
        HandleTerritoryStrategyAction(Action,*Session);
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
    if (Action.StartsWith(TEXT("nav/"))) { ResetTurnFormationEditor(); SourceRecordAction.Reset(); }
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
    if (Action.StartsWith(TEXT("codex/"))) { HandleCodexAction(Action); return; }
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
    if (Action==TEXT("restore-ruler") || Action==TEXT("create-ruler"))
    {
        if (Session->IsBoundToStoredRuler()) { RefreshFromCanonical(); return; }
        const bool bRestore=Action==TEXT("restore-ruler");
        const bool bBound=bRestore?Session->TryRestoreLocalRuler(Error):Session->CreateLocalRuler(Error);
        if (!bBound)
        {
            PlayerActionContext=bRestore?(Error.IsEmpty()?TEXT("missing-ruler"):TEXT("recovery")):TEXT("create-ruler");
            LastUiError=Error.IsEmpty()?FString(TEXT("Local Ruler was not bound.")):Error;
            // Do not immediately retry a failed operation or replace its
            // message with the result of an unrelated automatic restore.
            BuildCurrentPage();
            return;
        }
        LastUiError.Reset();
        RefreshFromCanonical();
        return;
    }
    if (Action == TEXT("presentation/lobby"))
    {
        auto* VisualCore=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        const bool bCurrent=Session->IsBoundToStoredRuler() && Session->CurrentDestination==EOGRulerPrimaryDestination::Home &&
            MainVisual.Surface==TEXT("Lobby") && MainVisual.Ruler==Session->BoundRulerId &&
            MainVisual.Copy==Session->SelectedManifestationId && MainVisual.Check(VisualCore) &&
            Session->OwnedRoster.ContainsByPredicate([&](const auto& Identity)
            {
                return Identity.IdentityId==MainVisual.Identity && Identity.Manifestations.ContainsByPredicate([&](const auto& Copy)
                { return Copy.ManifestationId==MainVisual.Copy && Copy.ActiveVersionId==MainVisual.Version && !Copy.bLocked; });
            });
        if (!bCurrent) Error=TEXT("The selected Manifestation changed.");
        else FOGGate12CharacterPresentationPreferences::Save(FOGPlayerProfileSettingsService::DefaultProfilePath(),
            MainVisual.Ruler,MainVisual.Identity,MainVisual.Copy,!MainVisual.bThreeDimensional,Error);
    }
    else if (Action == TEXT("presentation/toggle"))
    {
        const auto* Identity=Session->OwnedRoster.FindByPredicate([&](const auto& Row)
            { return Row.IdentityId==OpenIdentityStableId; });
        const bool bDisplayed=Session->IsBoundToStoredRuler() &&
            Session->CurrentDestination==EOGRulerPrimaryDestination::Characters &&
            Identity && ViewedManifestation(*Identity)==DisplayedDetailManifestation &&
            Identity->Manifestations.ContainsByPredicate([&](const auto& Copy)
            { return Copy.ManifestationId==DisplayedDetailManifestation &&
                Copy.ActiveVersionId==DisplayedDetailVersion && !Copy.bLocked; });
        if (!bDisplayed) Error=TEXT("The selected Manifestation changed.");
        else
        {
            const bool bNext=!bPrefer3DCharacterPresentation;
            if (FOGGate12CharacterPresentationPreferences::Save(
                FOGPlayerProfileSettingsService::DefaultProfilePath(),Session->BoundRulerId,OpenIdentityStableId,
                DisplayedDetailManifestation,bNext,Error))
                bPrefer3DCharacterPresentation=bNext;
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
            InspectedManifestation={};
            bPrefer3DCharacterPresentation = false;
            ReleasePreviewStage();
        }
    }
    else if (Action.StartsWith(TEXT("map/")))
    {
        if (TerritoryMapWidget)
        {
            if (Action == TEXT("map/zoom-in")) TerritoryMapWidget->StepZoom(1.3f);
            else if (Action == TEXT("map/zoom-out")) TerritoryMapWidget->StepZoom(1.f/1.3f);
            else if (Action == TEXT("map/center")) TerritoryMapWidget->RecenterView();
            SaveTerritoryMapView();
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
        const auto* Identity=Session->OwnedRoster.FindByPredicate([&](const auto& Row)
            { return Row.IdentityId==OpenIdentityStableId; });
        const auto* Selected=Identity?Identity->Manifestations.FindByPredicate([&](const auto& Row)
            { return Row.ManifestationId==DisplayedDetailManifestation && Row.ManifestationId==ViewedManifestation(*Identity) &&
                Row.ActiveVersionId==DisplayedDetailVersion && !Row.bLocked; }):nullptr;
        const auto* Art=Selected && VisualCatalog && Session->CurrentDestination==EOGRulerPrimaryDestination::Characters
            ?VisualCatalog->FindExact(OpenIdentityStableId,DisplayedDetailVersion,GetVisualPackageHost()):nullptr;
        const auto* Choice=Art?Art->ApprovedWardrobeChoices.FindByPredicate([&](FName Name)
            { return Action.Equals(WardrobeAction(DisplayedDetailManifestation,DisplayedDetailVersion,Name),ESearchCase::CaseSensitive); }):nullptr;
        if (!Choice) Error=TEXT("The displayed wardrobe is no longer available.");
        else if (Session->SelectOwnedWardrobeChoice(OpenIdentityStableId,DisplayedDetailManifestation,
            VisualCatalog,*Choice,DisplayedDetailVersion,DisplayedAppearanceRevision,Error))
        {
            if (!Error.IsEmpty()) PlayerActionContext=TEXT("appearance-saved");
        }
        else if (Error.IsEmpty()) Error=TEXT("The displayed wardrobe could not be applied.");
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
        const FString Record=Action.Mid(8);
        if (Record.Len()!=1 || Record[0]<TEXT('0') || Record[0]>TEXT('3')) return;
        RecordsSection=Record[0]-TEXT('0');
    }
    else if (Action.StartsWith(TEXT("nav/")))
    {
        const FString Page=Action.Mid(4);
        if (Page.Len()!=1 || Page[0]<TEXT('0') || Page[0]>TEXT('4')) return;
        const int32 Index=Page[0]-TEXT('0');
        OpenIdentityIndex = INDEX_NONE;
        OpenIdentityStableId = FOGContentId();
        InspectedManifestation={};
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
        const FOGContentId Id(Action.Mid(FString(TEXT("identity/")).Len()));
        if (!Id.IsValid() || Session->CurrentDestination!=EOGRulerPrimaryDestination::Characters) return;
        const int32 Index=Session->OwnedRoster.IndexOfByPredicate([&](const auto& Row){return Row.IdentityId==Id;});
        const FOGEntityId DisplayedCopy=RosterDisplayedCopies.FindRef(Id);
        if (!RosterGrid || RosterSearchDelay>0.f || Session->BoundRulerId!=RosterViewRuler ||
            Index==INDEX_NONE || !DisplayedCopy.IsValid() ||
            !Session->OwnedRoster[Index].Manifestations.ContainsByPredicate([&](const auto& Copy)
                { return Copy.ManifestationId==DisplayedCopy; }))
        { PlayerActionContext=TEXT("selection-changed"); Error=TEXT("The displayed character left the roster."); }
        else
        {
            OpenIdentityIndex=Index;
            OpenIdentityStableId=Id;
            // A filtered sibling opens for inspection. This does not write
            // the selected copy, change control or select the strongest one.
            InspectedManifestation=DisplayedCopy;
            CharacterSection=0;
            SourceRecordAction.Reset();
            LoadSelectedPresentationPreference(Session,Error);
        }
    }
    else if (Action.StartsWith(TEXT("select/")))
    {
        PlayerActionContext=TEXT("control");
        const auto* Identity=Session->OwnedRoster.FindByPredicate([&](const auto& Row)
            { return Row.IdentityId==OpenIdentityStableId; });
        if (Session->CurrentDestination!=EOGRulerPrimaryDestination::Characters || !Identity ||
            !DisplayedDetailManifestation.IsValid() || ViewedManifestation(*Identity)!=DisplayedDetailManifestation ||
            Action!=TEXT("select/")+DisplayedDetailManifestation.ToString() ||
            !Identity->Manifestations.ContainsByPredicate([&](const auto& Copy)
            { return Copy.ManifestationId==DisplayedDetailManifestation && !Copy.bLocked && Copy.ActiveVersionId==DisplayedDetailVersion; }))
        { Error=TEXT("The displayed copy changed before it could be selected."); }
        else if (Session->SelectOwnedManifestation(OpenIdentityStableId,DisplayedDetailManifestation,Error))
        {
            InspectedManifestation=DisplayedDetailManifestation;
            OpenIdentityIndex=Session->OwnedRoster.IndexOfByPredicate([&](const auto& Row){return Row.IdentityId==OpenIdentityStableId;});
            LoadSelectedPresentationPreference(Session,Error);
        }
    }
    else if (Action == TEXT("back"))
    {
        OpenIdentityIndex=INDEX_NONE;
        OpenIdentityStableId={};
        InspectedManifestation={};
        SourceRecordAction.Reset();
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
