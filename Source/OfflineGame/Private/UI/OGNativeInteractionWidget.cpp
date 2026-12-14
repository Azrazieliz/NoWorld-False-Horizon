#include "UI/OGNativeInteractionWidget.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "UI/OGNativeUiStyle.h"
#include "Misc/ScopeExit.h"


#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Overlay.h"
#include "Components/ProgressBar.h"
#include "Components/ButtonSlot.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/SafeZone.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Interaction/OGFoundationInteractionHost.h"
#include "Misc/Paths.h"
#include "InputCoreTypes.h"

namespace
{
FSlateFontInfo InteractionFont(int32 Size, bool Heading = false)
{
    return FSlateFontInfo(Heading
        ? FPaths::ProjectContentDir() / TEXT("Slate/Fonts/Cinzel-Bold.ttf")
        : FPaths::EngineContentDir() / TEXT("Slate/Fonts/Roboto-Medium.ttf"), static_cast<float>(Size));
}
}

void UOGInteractionActionButton::Invoke() { if (Screen) Screen->Activate(Action,RowRevision); }

void UOGNativeInteractionWidget::BindHost(UOGFoundationInteractionHost* InHost)
{
    if (Host.Get() == InHost) { bClosing=false; RowsSignature.Reset(); Refresh(); return; }
    Host = InHost; RowsSignature.Reset(); PresentedWitness.Reset(); LiveButtons.Reset(); ++RowRevision; bClosing=false;
    if (Actions) Actions->ClearChildren();
    if (Host.IsValid()) Host->Initialize();
    Refresh();
}

void UOGNativeInteractionWidget::NativeConstruct()
{
    ON_SCOPE_EXIT { if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this); };

    Super::NativeConstruct(); SetIsFocusable(true); bClosing=false;
    if (!WidgetTree) return;
    if (WidgetTree->RootWidget) { RowsSignature.Reset(); Refresh(); return; }
    auto* Safe = WidgetTree->ConstructWidget<USafeZone>();
    WidgetTree->RootWidget = Safe;
    auto* Canvas = WidgetTree->ConstructWidget<UCanvasPanel>(); Safe->AddChild(Canvas);
    auto* Panel = WidgetTree->ConstructWidget<UBorder>();
    Panel->SetBrushColor(FLinearColor(.009f, .007f, .019f, .95f));
    Panel->SetPadding(FMargin(20));
    auto* RootCanvasSlot = Canvas->AddChildToCanvas(FOGNativeUiStyle::Surface(*WidgetTree,Panel));
    RootCanvasSlot->SetAnchors(FAnchors(.04f, .08f, .60f, .92f)); RootCanvasSlot->SetOffsets(FMargin(0));
    auto* Column = WidgetTree->ConstructWidget<UVerticalBox>(); Panel->AddChild(Column);
    auto* Title = WidgetTree->ConstructWidget<UTextBlock>();
    Title->SetText(FText::FromString(TEXT("INTERACTION"))); Title->SetFont(InteractionFont(28, true));
    Title->SetColorAndOpacity(FSlateColor(FLinearColor(.82f, .73f, .57f, 1)));
    Column->AddChildToVerticalBox(Title)->SetPadding(FMargin(0, 0, 0, 12));
    Status = WidgetTree->ConstructWidget<UTextBlock>(); Status->SetAutoWrapText(true);
    Status->SetFont(InteractionFont(18)); Status->SetColorAndOpacity(FSlateColor(FLinearColor(.76f, .75f, .82f, 1)));
    Column->AddChildToVerticalBox(Status)->SetPadding(FMargin(0, 0, 0, 14));
    CurrentActivity=WidgetTree->ConstructWidget<UTextBlock>(); CurrentActivity->SetAutoWrapText(true);
    FOGNativeUiStyle::StyleText(*CurrentActivity,EOGNativeTextRole::Heading);
    Column->AddChildToVerticalBox(CurrentActivity)->SetPadding(FMargin(0,0,0,4));
    Progress=WidgetTree->ConstructWidget<UProgressBar>(); Progress->SetFillColorAndOpacity(FLinearColor(.78f,.66f,.44f,1));
    Column->AddChildToVerticalBox(Progress)->SetPadding(FMargin(0,0,0,6));
    QueueStatus=WidgetTree->ConstructWidget<UTextBlock>(); QueueStatus->SetAutoWrapText(true);
    FOGNativeUiStyle::StyleText(*QueueStatus,EOGNativeTextRole::Caption);
    auto* Scroll = WidgetTree->ConstructWidget<UScrollBox>();
    Column->AddChildToVerticalBox(Scroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    auto* ScrollContent=WidgetTree->ConstructWidget<UVerticalBox>(); Scroll->AddChild(ScrollContent);
    ScrollContent->AddChildToVerticalBox(QueueStatus)->SetPadding(FMargin(0,0,0,8));
    Actions = WidgetTree->ConstructWidget<UVerticalBox>(); ScrollContent->AddChildToVerticalBox(Actions);
    RowsSignature.Reset(); Refresh();
}

void UOGNativeInteractionWidget::AddButton(FName Action, const FString& Label, bool Enabled)
{
    auto* Bounds = WidgetTree->ConstructWidget<USizeBox>(); Bounds->SetMinDesiredHeight(56);
    Actions->AddChildToVerticalBox(Bounds)->SetPadding(FMargin(0, 0, 0, 9));
    auto* Button = WidgetTree->ConstructWidget<UOGInteractionActionButton>();
    Button->Screen = this; Button->Action = Action; Button->RowRevision=RowRevision; Button->SetIsEnabled(Enabled); LiveButtons.Add(Button);
    Button->SetBackgroundColor(FLinearColor(.075f, .047f, .10f, 1));
    Button->OnClicked.AddDynamic(Button, &UOGInteractionActionButton::Invoke);
    FOGNativeUiStyle::SkinButton(*Button); Bounds->AddChild(FOGNativeUiStyle::Surface(*WidgetTree,Button,EOGNativeSurface::Action));
    auto* Text = WidgetTree->ConstructWidget<UTextBlock>();
    Text->SetText(FText::FromString(Label)); Text->SetFont(InteractionFont(20)); Text->SetAutoWrapText(true);
    Text->SetColorAndOpacity(FSlateColor(Enabled ? FLinearColor(.9f, .88f, .93f, 1) : FLinearColor(.39f, .38f, .43f, 1)));
    if (auto* Child = Cast<UButtonSlot>(Button->AddChild(Text)))
    { Child->SetPadding(FMargin(12, 10)); Child->SetVerticalAlignment(VAlign_Center); }
}

void UOGNativeInteractionWidget::Refresh()
{
    const FString ThemeSignatureBefore=RowsSignature;
    ON_SCOPE_EXIT { if (RowsSignature!=ThemeSignatureBefore) if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this); };

    if (!Actions || !Status) return;
    if (bClosing) return;
    if (!Host.IsValid())
    {
        Status->SetText(FText::FromString(TEXT("This interaction is no longer available. Return to your journey.")));
        if (CurrentActivity) CurrentActivity->SetVisibility(ESlateVisibility::Collapsed);
        if (QueueStatus) QueueStatus->SetVisibility(ESlateVisibility::Collapsed);
        if (Progress) Progress->SetVisibility(ESlateVisibility::Collapsed);
        if (RowsSignature!=TEXT("unavailable"))
        { RowsSignature=TEXT("unavailable"); PresentedWitness.Reset(); ++RowRevision; Actions->ClearChildren(); LiveButtons.Reset(); AddButton(TEXT("screen_close"),TEXT("Return to World"),true); }
        return;
    }
    Status->SetText(FOGNativeUiStyle::ActivityStatus(Host->GetPlayerStatus()));
    const auto View=Host->ReadPlayerView();
    if (CurrentActivity)
    {
        CurrentActivity->SetVisibility(View.bActive?ESlateVisibility::HitTestInvisible:ESlateVisibility::Collapsed);
        CurrentActivity->SetText(FText::FromString(View.ActiveLabel));
    }
    if (Progress)
    {
        Progress->SetVisibility(View.bHasProgress?ESlateVisibility::HitTestInvisible:ESlateVisibility::Collapsed);
        Progress->SetPercent(static_cast<float>(View.Progress));
    }
    if (QueueStatus)
    {
        QueueStatus->SetVisibility(View.bActive?ESlateVisibility::HitTestInvisible:ESlateVisibility::Collapsed);
        FString Caption=FString::Join(View.Participants,TEXT("  |  "));
        if (!View.Queue.IsEmpty()) Caption+=TEXT("\nNext: ")+FString::Join(View.Queue,TEXT(" → "));
        QueueStatus->SetText(FText::FromString(Caption));
    }
    const FString Witness=Host->ReadControlWitness();
    const auto Rows = Host->GetRows(); FString Signature=Witness+TEXT("|rows:");
    for (const auto& Row : Rows) Signature += Row.Id.ToString() + TEXT("|") + Row.Label + (Row.bEnabled ? TEXT("1;") : TEXT("0;"));
    if (Signature == RowsSignature) return;
    // Keep the touch target under a held finger; activation revalidates the
    // exact session, occurrence, sequence and control after release.
    for (const auto& Button:LiveButtons) if (Button.IsValid() && Button->IsPressed()) return;
    RowsSignature = Signature; PresentedWitness=Witness; ++RowRevision; Actions->ClearChildren(); LiveButtons.Reset();
    for (const auto& Row : Rows) AddButton(Row.Id, Row.Label, Row.bEnabled && !Witness.IsEmpty());
    if (!View.bActive) AddButton(TEXT("screen_close"), TEXT("Return to World"), true);
}

void UOGNativeInteractionWidget::Activate(FName Action,uint64 Revision)
{
    if (bClosing || bActivating || (Revision!=0 && Revision!=RowRevision)) return;
    TGuardValue<bool> Guard(bActivating,true);
    if (Action == TEXT("screen_close"))
    {
        // Back suspends a running activity; ending it is an explicit action.
        if (Host.IsValid() && Host->IsActive())
        {
            FString Error;
            if (!Host->SuspendForRecovery(TEXT("player_back"),Error)) { Refresh(); return; }
        }
        bClosing=true; ++RowRevision; OnClosed.Broadcast(); return;
    }
    if (!Host.IsValid()) { Refresh(); return; }
    const auto Rows=Host->GetRows();
    if (!Rows.ContainsByPredicate([&](const auto& Row){return Row.Id==Action && Row.bEnabled;}))
    { Refresh(); return; }
    if (PresentedWitness.IsEmpty() || PresentedWitness!=Host->ReadControlWitness()) { Refresh(); return; }
    const bool Accepted=Host->ActivateRow(Action,PresentedWitness);
    if (Accepted && (Action.ToString().StartsWith(TEXT("object_offers.")) ||
        ((Action==TEXT("suspend") || Action==TEXT("exit")) && !Host->IsActive())))
    { bClosing=true; ++RowRevision; OnClosed.Broadcast(); return; }
    Refresh();
}

FReply UOGNativeInteractionWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Event)
{
    if (Event.GetKey()==EKeys::Escape || Event.GetKey()==EKeys::Android_Back ||
        Event.GetKey()==EKeys::Gamepad_FaceButton_Right)
    { if (!Event.IsRepeat()) Activate(TEXT("screen_close")); return FReply::Handled(); }
    return Super::NativeOnKeyDown(Geometry,Event);
}

void UOGNativeInteractionWidget::InterruptForCombat()
{
    // The host/core owns the committed combat handoff and durable suspension.
    // The view must never replace it with an ordinary cancellation.
    bClosing=true; ++RowRevision; PresentedWitness.Reset();
}

void UOGNativeInteractionWidget::NativeTick(const FGeometry& Geometry, float DeltaSeconds)
{
    Super::NativeTick(Geometry, DeltaSeconds);
    // Only recompose on a change of actual safe-area proportions. The staged
    // scene remains visible in landscape and long queues scroll with controls.
    if (WidgetTree && WidgetTree->RootWidget)
        if (auto* Safe = Cast<USafeZone>(WidgetTree->RootWidget);Safe&&Safe->GetChildrenCount()>0)
            if (auto* Canvas = Cast<UCanvasPanel>(Safe->GetChildAt(0));Canvas&&Canvas->GetChildrenCount()>0)
                if (auto* ActiveCanvasSlot = Cast<UCanvasPanelSlot>(Canvas->GetChildAt(0)->Slot))
                {
                    const auto Size=Geometry.GetLocalSize();
                    if (Size.X>0.f&&Size.Y>0.f)
                    {
                        const bool Wide=Size.X>=Size.Y*1.25f;
                        const float Right=Wide?FMath::Clamp(520.f/static_cast<float>(Size.X),.40f,.68f):.96f;
                        const FAnchors Target(.04f,.05f,Right,.95f);
                        const FAnchors Current=ActiveCanvasSlot->GetAnchors();
                        if (!Current.Minimum.Equals(Target.Minimum,.001f)||!Current.Maximum.Equals(Target.Maximum,.001f))
                            ActiveCanvasSlot->SetAnchors(Target);
                    }
                }
    RefreshElapsed += DeltaSeconds;
    if (RefreshElapsed >= .15f) { RefreshElapsed = 0; Refresh(); }
}
