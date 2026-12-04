#include "UI/OGImmersiveControls.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGImmersivePresentationSubsystem.h"
#include "Styling/CoreStyle.h"

void UOGImmersiveWidgetHost::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    if (!WidgetTree) return;
    Layers = WidgetTree->ConstructWidget<UCanvasPanel>();
    Layers->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    WidgetTree->RootWidget = Layers;
}

bool UOGImmersiveWidgetHost::Mount(UUserWidget* Widget, int32 Z)
{
    if (!Layers || !Widget) return false;
    if (Widget->GetParent() == Layers) return true;
    Widget->RemoveFromParent();
    auto* Slot = Layers->AddChildToCanvas(Widget);
    if (!Slot) return false;
    Slot->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
    Slot->SetOffsets(FMargin(0.f));
    Slot->SetZOrder(Z);
    return true;
}

void UOGImmersiveWidgetHost::Unmount(UUserWidget* Widget)
{
    if (Layers && Widget && Widget->GetParent() == Layers) Layers->RemoveChild(Widget);
}

void UOGImmersiveControlButton::Execute()
{
    if (Menu) Menu->Execute(Command);
}

void UOGImmersiveControls::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    if (!WidgetTree) return;

    auto* Root = WidgetTree->ConstructWidget<UCanvasPanel>();
    Root->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    WidgetTree->RootWidget = Root;
    auto* Panel = WidgetTree->ConstructWidget<UBorder>();
    Panel->SetBrushColor(FLinearColor(.025f, .019f, .042f, .97f));
    Panel->SetPadding(FMargin(20.f));
    auto* PanelSlot = Root->AddChildToCanvas(Panel);
    PanelSlot->SetAnchors(FAnchors(.5f, .5f));
    PanelSlot->SetAlignment(FVector2D(.5f, .5f));
    PanelSlot->SetAutoSize(true);
    auto* Body = WidgetTree->ConstructWidget<UVerticalBox>();
    Panel->SetContent(Body);

    auto Add = [&](const TCHAR* Label, const TCHAR* Command)
    {
        auto* Button = WidgetTree->ConstructWidget<UOGImmersiveControlButton>();
        Button->Menu = this;
        Button->Command = FName(Command);
        Button->OnClicked.AddDynamic(Button, &UOGImmersiveControlButton::Execute);
        auto* Text = WidgetTree->ConstructWidget<UTextBlock>();
        Text->SetText(FText::FromString(Label));
        Text->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 25));
        Text->SetMargin(FMargin(20.f, 8.f));
        Text->SetVisibility(ESlateVisibility::HitTestInvisible);
        Button->AddChild(Text);
        Body->AddChildToVerticalBox(Button)->SetPadding(FMargin(0.f, 3.f));
    };
    Add(TEXT("Return to game"), TEXT("close"));
    Add(TEXT("Ruler interface"), TEXT("OG.World.Ruler"));
    Add(TEXT("Pause or resume"), TEXT("OG.Pause.Toggle"));
    Add(TEXT("Recenter view"), TEXT("recenter"));
    Add(TEXT("Exit VR"), TEXT("exit"));

    StatusLine = WidgetTree->ConstructWidget<UTextBlock>();
    StatusLine->SetAutoWrapText(true);
    StatusLine->SetWrapTextAt(460.f);
    StatusLine->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 21));
    StatusLine->SetVisibility(ESlateVisibility::Collapsed);
    Body->AddChildToVerticalBox(StatusLine);
}

void UOGImmersiveControls::SetPresentationStatus(const FString& Status)
{
    if (!StatusLine) return;
    StatusLine->SetText(FText::FromString(Status));
    StatusLine->SetVisibility(Status.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
}

void UOGImmersiveControls::Execute(FName Command)
{
    if (auto* VR = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGImmersivePresentationSubsystem>() : nullptr)
        VR->InvokeWorldControl(Command);
}
