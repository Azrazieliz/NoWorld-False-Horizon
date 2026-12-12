#include "UI/OGNativeWorldLoadingWidget.h"

#include "UI/OGNativePresentationBackdrop.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/ButtonSlot.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/SafeZone.h"
#include "Components/ProgressBar.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"

void UOGNativeWorldLoadingWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    SetIsFocusable(true);
    auto* Safe=WidgetTree->ConstructWidget<USafeZone>();
    Safe->SetSidesToPad(true,true,true,true);
    WidgetTree->RootWidget=Safe;
    Canvas=WidgetTree->ConstructWidget<UCanvasPanel>();
    Safe->AddChild(Canvas);
    Backdrop=WidgetTree->ConstructWidget<UOGNativePresentationBackdrop>();
    Backdrop->Configure(TEXT("loading"));
    auto* BackdropSlot=Canvas->AddChildToCanvas(Backdrop);
    BackdropSlot->SetAnchors(FAnchors(0,0,1,1));
    BackdropSlot->SetOffsets(FMargin(0));
    Backdrop->SetVisibility(ESlateVisibility::HitTestInvisible);
    Card=WidgetTree->ConstructWidget<UBorder>();
    Card->SetBrushColor(FLinearColor(.015f,.018f,.028f,.97f));
    Card->SetPadding(FMargin(28,24));
    auto* Rows=WidgetTree->ConstructWidget<UVerticalBox>();
    Card->AddChild(Rows);
    Heading=WidgetTree->ConstructWidget<UTextBlock>();
    FOGNativeUiStyle::StyleText(*Heading,EOGNativeTextRole::Heading);
    Heading->SetAutoWrapText(true);
    Rows->AddChildToVerticalBox(Heading)->SetPadding(FMargin(0,0,0,10));
    Description=WidgetTree->ConstructWidget<UTextBlock>();
    FOGNativeUiStyle::StyleText(*Description,EOGNativeTextRole::Body);
    Description->SetAutoWrapText(true);
    Rows->AddChildToVerticalBox(Description)->SetPadding(FMargin(0,0,0,18));
    Milestones=WidgetTree->ConstructWidget<UTextBlock>();
    FOGNativeUiStyle::StyleText(*Milestones,EOGNativeTextRole::Caption);
    Milestones->SetAutoWrapText(true);
    Rows->AddChildToVerticalBox(Milestones)->SetPadding(FMargin(0,0,0,8));
    ProgressBar=WidgetTree->ConstructWidget<UProgressBar>();
    ProgressBar->SetFillColorAndOpacity(FLinearColor(.78f,.68f,.47f,1.f));
    auto* ProgressBounds=WidgetTree->ConstructWidget<USizeBox>();
    ProgressBounds->SetHeightOverride(7.f);
    ProgressBounds->AddChild(ProgressBar);
    Rows->AddChildToVerticalBox(ProgressBounds)->SetPadding(FMargin(0,0,0,14));
    auto* Button=WidgetTree->ConstructWidget<UButton>();
    FOGNativeUiStyle::SkinButton(*Button);
    Button->OnClicked.AddDynamic(this,&ThisClass::KeepBrowsing);
    auto* Caption=WidgetTree->ConstructWidget<UTextBlock>();
    BrowseCaption=Caption;
    Caption->SetText(NSLOCTEXT("NoWorld","LoadingKeepBrowsing","Keep browsing"));
    FOGNativeUiStyle::StyleText(*Caption,EOGNativeTextRole::Body);
    if (auto* Slot=Cast<UButtonSlot>(Button->AddChild(Caption)))
    { Slot->SetPadding(FMargin(20,14)); Slot->SetHorizontalAlignment(HAlign_Center); }
    BrowseAction=FOGNativeUiStyle::Surface(*WidgetTree,Button,EOGNativeSurface::Action);
    Rows->AddChildToVerticalBox(BrowseAction);
    CardBounds=WidgetTree->ConstructWidget<USizeBox>();
    CardBounds->AddChild(Card);
    Canvas->AddChildToCanvas(CardBounds);
    ApplyLayout(FVector2D(640,960));
    if (auto* Style=UOGReactiveUiSubsystem::Find(this)) Style->TrackTree(this);
}

void UOGNativeWorldLoadingWidget::Observe(const FOGPackagedWorldLoadProgress& Progress)
{
    if (bHasObserved && Observed==Progress) return;
    Observed=Progress; bHasObserved=true;
    if (!Heading || !Description || !Milestones || !ProgressBar) return;
    const auto State=Progress.State;
    const bool bPreparing=State==EOGPackagedWorldLoadState::Loading || State==EOGPackagedWorldLoadState::MakingVisible;
    const int32 Completed=(Progress.bContentAdmitted?1:0)+(Progress.bLocationLoaded?1:0)+
        (Progress.bSceneVisible?1:0)+(Progress.bEnvironmentMeasured && Progress.RequiredAreas==Progress.ReadyAreas?1:0);
    // Four actual completed milestones, deliberately not a percentage of time or data.
    ProgressBar->SetVisibility(bPreparing?ESlateVisibility::HitTestInvisible:ESlateVisibility::Collapsed);
    ProgressBar->SetPercent(static_cast<float>(Completed)/4.f);
    FString Detail;
    if (bPreparing)
    {
        Detail=FString::Printf(TEXT("%d of 4 preparation stages complete"),Completed);
        if (Progress.bEnvironmentMeasured && Progress.RequiredAreas>0)
            Detail+=FString::Printf(TEXT("  |  Environment: %d of %d ready"),Progress.ReadyAreas,Progress.RequiredAreas);
    }
    else if (State==EOGPackagedWorldLoadState::Unavailable) Detail=TEXT("Preparation stopped. Your saved world has not been replaced.");
    else if (State==EOGPackagedWorldLoadState::Releasing) Detail=TEXT("Waiting for the previous location to close.");
    Milestones->SetText(FText::FromString(Detail));
    switch (State)
    {
    case EOGPackagedWorldLoadState::Loading:
        Heading->SetText(NSLOCTEXT("NoWorld","LoadingWorld","Preparing the world"));
        Description->SetText(Progress.bSceneVisible ?
            NSLOCTEXT("NoWorld","LoadingEnvironmentDetail","Preparing the environment before your character enters.") :
            NSLOCTEXT("NoWorld","LoadingWorldDetail","Loading your character's location. You can continue browsing while it prepares."));
        break;
    case EOGPackagedWorldLoadState::MakingVisible:
        Heading->SetText(NSLOCTEXT("NoWorld","LoadingVisible","Opening the world"));
        Description->SetText(NSLOCTEXT("NoWorld","LoadingVisibleDetail","Preparing the scene for your character."));
        break;
    case EOGPackagedWorldLoadState::Releasing:
        Heading->SetText(NSLOCTEXT("NoWorld","LoadingRelease","Closing the previous location"));
        Description->SetText(NSLOCTEXT("NoWorld","LoadingReleaseDetail","Finishing the scene transition. Your saved location is preserved."));
        break;
    case EOGPackagedWorldLoadState::Unavailable:
        Heading->SetText(NSLOCTEXT("NoWorld","LoadingUnavailable","The world could not open"));
        Description->SetText(NSLOCTEXT("NoWorld","LoadingUnavailableDetail","Return to Home and try again. If this continues, check the installed content for this location in Records."));
        break;
    default: break;
    }
}

void UOGNativeWorldLoadingWidget::KeepBrowsing()
{
    bCompact=!bCompact;
    if (Backdrop) Backdrop->SetPresentationActive(!bCompact);
    ApplyLayout(LastSize);
}
FReply UOGNativeWorldLoadingWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key)
{
    if (Key.GetKey()==EKeys::Escape || Key.GetKey()==EKeys::Android_Back ||
        Key.GetKey()==EKeys::Gamepad_FaceButton_Right)
    {
        if (bCompact) return FReply::Unhandled();
        KeepBrowsing(); return FReply::Handled();
    }
    return Super::NativeOnKeyDown(Geometry,Key);
}
void UOGNativeWorldLoadingWidget::ApplyLayout(FVector2D Size)
{
    LastSize=Size;
    if (!Card || !CardBounds) return;
    auto* Slot=Cast<UCanvasPanelSlot>(CardBounds->Slot);
    if (!Slot) return;
    const bool Wide=Size.X>Size.Y;
    Slot->SetAutoSize(true);
    Slot->SetAnchors(bCompact?FAnchors(.5f,0):FAnchors(.5f,.68f));
    Slot->SetAlignment(bCompact?FVector2D(.5f,0):FVector2D(.5f,.5f));
    Slot->SetOffsets(FMargin(0,bCompact?10.f:0.f,0,0));
    CardBounds->SetWidthOverride(FMath::Min(Size.X*.88f,Wide?700.f:840.f));
    // The full-screen layer is visual only. Only the card consumes pointer input.
    SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    if (Backdrop) Backdrop->SetVisibility(bCompact?ESlateVisibility::Collapsed:ESlateVisibility::HitTestInvisible);
    Description->SetVisibility(bCompact?ESlateVisibility::Collapsed:ESlateVisibility::HitTestInvisible);
    if (BrowseAction) BrowseAction->SetVisibility(ESlateVisibility::Visible);
    if (BrowseCaption) BrowseCaption->SetText(bCompact?NSLOCTEXT("NoWorld","LoadingExpand","Show progress"):
        NSLOCTEXT("NoWorld","LoadingKeepBrowsing","Keep browsing"));
    Card->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
}
void UOGNativeWorldLoadingWidget::NativeTick(const FGeometry& Geometry,float DeltaSeconds)
{
    Super::NativeTick(Geometry,DeltaSeconds);
    if (!Geometry.GetLocalSize().Equals(LastSize,1.f)) ApplyLayout(Geometry.GetLocalSize());
}
void UOGNativeWorldLoadingWidget::ReleasePresentation()
{
    if (Backdrop) Backdrop->SetPresentationActive(false);
    RemoveFromParent();
}
void UOGNativeWorldLoadingWidget::NativeDestruct()
{
    if (Backdrop) Backdrop->SetPresentationActive(false);
    Super::NativeDestruct();
}
bool UOGNativeWorldLoadingSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
    const auto* World=Cast<UWorld>(Outer);
    return World && World->IsGameWorld() && Super::ShouldCreateSubsystem(Outer);
}
void UOGNativeWorldLoadingSubsystem::Tick(float)
{
    UWorld* World=GetWorld();
    if (!World || !World->GetGameInstance()) return;
    const auto* Streaming=World->GetGameInstance()->GetSubsystem<UOGPackagedWorldSubsystem>();
    const auto Progress=Streaming?Streaming->ReadLoadProgress():FOGPackagedWorldLoadProgress();
    const auto State=Progress.State;
    const bool Pending=State==EOGPackagedWorldLoadState::Loading || State==EOGPackagedWorldLoadState::MakingVisible ||
        State==EOGPackagedWorldLoadState::Releasing || State==EOGPackagedWorldLoadState::Unavailable;
    if (Pending && !Screen)
    {
        if (auto* Controller=World->GetFirstPlayerController();Controller && Controller->IsLocalController())
        {
            Screen=CreateWidget<UOGNativeWorldLoadingWidget>(Controller,UOGNativeWorldLoadingWidget::StaticClass());
            if (Screen) { Screen->AddToPlayerScreen(90); Screen->Observe(Progress); }
        }
    }
    else if (!Pending && Screen)
    { Screen->ReleasePresentation(); Screen=nullptr; }
    if (Screen) Screen->Observe(Progress);
}
void UOGNativeWorldLoadingSubsystem::Deinitialize()
{
    if (Screen) Screen->ReleasePresentation();
    Screen=nullptr;
    Super::Deinitialize();
}
