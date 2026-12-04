#include "UI/OGImmersiveControls.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "GameFramework/PlayerController.h"
#include "Runtime/OGImmersivePresentationSubsystem.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "World/OGStartingRegionPresentation.h"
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

void UOGImmersiveReticle::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    if (!WidgetTree) return;
    auto* Dot = WidgetTree->ConstructWidget<UTextBlock>();
    Dot->SetText(FText::FromString(TEXT("•")));
    Dot->SetColorAndOpacity(FLinearColor(.96f, .86f, .64f, 1.f));
    Dot->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Bold"), 32));
    Dot->SetJustification(ETextJustify::Center);
    Dot->SetVisibility(ESlateVisibility::HitTestInvisible);
    WidgetTree->RootWidget = Dot;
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
    auto* Bounds = WidgetTree->ConstructWidget<USizeBox>();
    Bounds->SetWidthOverride(520.f);
    Bounds->SetMaxDesiredHeight(700.f);
    Panel->SetContent(Bounds);
    auto* Scroll = WidgetTree->ConstructWidget<UScrollBox>();
    Bounds->AddChild(Scroll);
    auto* Body = WidgetTree->ConstructWidget<UVerticalBox>();
    Scroll->AddChild(Body);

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
        Labels.Add(Button->Command, Text);
        Body->AddChildToVerticalBox(Button)->SetPadding(FMargin(0.f, 3.f));
    };
    Add(TEXT("Return to game"), TEXT("close"));
    Add(TEXT("Ruler interface"), TEXT("OG.World.Ruler"));
    Add(TEXT("Pause or resume"), TEXT("OG.Pause.Toggle"));
    Add(TEXT("Recenter view"), TEXT("recenter"));
    Add(TEXT("Exit VR"), TEXT("exit"));
    Add(TEXT("Interact"), TEXT("OG.World.Interact"));
    Add(TEXT("Jump or ascend"), TEXT("xr.jump"));
    Add(TEXT("Descend"), TEXT("OG.World.Descend"));
    Add(TEXT("Dodge"), TEXT("xr.dodge"));
    Add(TEXT("Attack"), TEXT("xr.attack"));
    Add(TEXT("Aim"), TEXT("OG.World.Aim"));
    Add(TEXT("Interaction hand"), TEXT("xr.hand"));
    Add(TEXT("Turn mode"), TEXT("xr.turn"));
    Add(TEXT("Movement mode"), TEXT("xr.teleport"));
    Add(TEXT("Movement speed"), TEXT("xr.move"));
    Add(TEXT("Player height"), TEXT("xr.seated"));
    Add(TEXT("Reduce height"), TEXT("xr.height_down"));
    Add(TEXT("Increase height"), TEXT("xr.height_up"));
    Add(TEXT("Panel scale"), TEXT("xr.scale"));
    Add(TEXT("Camera effects"), TEXT("xr.effects"));
    Add(TEXT("Subtitles"), TEXT("xr.subtitles"));

    StatusLine = WidgetTree->ConstructWidget<UTextBlock>();
    StatusLine->SetAutoWrapText(true);
    StatusLine->SetWrapTextAt(460.f);
    StatusLine->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 21));
    StatusLine->SetVisibility(ESlateVisibility::Collapsed);
    Body->AddChildToVerticalBox(StatusLine);
}

void UOGImmersiveControls::RefreshLabels()
{
    const auto* VR = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGImmersivePresentationSubsystem>() : nullptr;
    if (!VR) return;
    const auto& Settings = VR->GetSettings();
    const auto* Mode = GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>();
    const bool bWorld = Mode && Mode->GetMode() == EOGPresentationMode::World;
    for (const FName Command : {FName(TEXT("OG.World.Interact")), FName(TEXT("xr.jump")),
        FName(TEXT("OG.World.Descend")), FName(TEXT("xr.dodge")), FName(TEXT("xr.attack")), FName(TEXT("OG.World.Aim")),
        FName(TEXT("OG.World.Ruler")), FName(TEXT("OG.Pause.Toggle"))})
        if (auto* Entry = Labels.Find(Command); Entry && *Entry && (*Entry)->GetParent())
            (*Entry)->GetParent()->SetVisibility(bWorld ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);

    auto Set = [&](const TCHAR* Command, const FString& Label)
    {
        if (auto* Entry = Labels.Find(FName(Command)); Entry && *Entry) (*Entry)->SetText(FText::FromString(Label));
    };

    Set(TEXT("xr.hand"), FString(TEXT("Action hand · ")) + (Settings.bLeftHanded ? TEXT("Left") : TEXT("Right")));
    Set(TEXT("xr.turn"), FString(TEXT("Turn · ")) + (Settings.bSmoothTurn ? TEXT("Smooth") : TEXT("Snap")));
    Set(TEXT("xr.teleport"), FString(TEXT("Movement · ")) +
        (Settings.bPreferTeleport ? TEXT("Teleport where available") : TEXT("Smooth")));
    Set(TEXT("xr.move"), FString::Printf(TEXT("Movement speed · %d%%"), FMath::RoundToInt(Settings.MoveScale * 100.f)));
    Set(TEXT("xr.seated"), FString(TEXT("Height · ")) + (Settings.bSeated ? TEXT("Seated") : TEXT("Standing")));
    Set(TEXT("xr.height_down"), FString::Printf(TEXT("Lower view · %+.0f cm"), Settings.HeightOffset));
    Set(TEXT("xr.height_up"), FString::Printf(TEXT("Raise view · %+.0f cm"), Settings.HeightOffset));
    Set(TEXT("xr.scale"), FString::Printf(TEXT("Panel scale · %d%%"), FMath::RoundToInt(Settings.UiScale * 100.f)));
    Set(TEXT("xr.effects"), FString(TEXT("Camera effects · ")) +
        (Settings.bReduceCameraEffects ? TEXT("Reduced") : TEXT("Standard")));
    if (const auto* Controller = GetOwningPlayer())
        if (const auto* Pawn = Cast<AOGWorldPrototypeCharacter>(Controller->GetPawn()))
        {
            Set(TEXT("xr.subtitles"), FString(TEXT("Subtitles · ")) + (Pawn->GetSubtitlesEnabled() ? TEXT("On") : TEXT("Off")));
            Set(TEXT("OG.Pause.Toggle"), Pawn->IsFoundationPauseMenuOpen() ? TEXT("Resume") : TEXT("Pause"));
        }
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
