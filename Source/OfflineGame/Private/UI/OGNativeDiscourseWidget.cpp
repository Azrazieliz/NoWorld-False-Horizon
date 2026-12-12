#include "UI/OGNativeDiscourseWidget.h"
#include "Runtime/OGNarrativePresentation.h"
#include "UI/OGNativeUiStyle.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Overlay.h"
#include "Components/SafeZone.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "InputCoreTypes.h"

void UOGNativeDiscourseWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    SetIsFocusable(true);
    auto* Safe=WidgetTree->ConstructWidget<USafeZone>();
    auto* Canvas=WidgetTree->ConstructWidget<UCanvasPanel>();
    WidgetTree->RootWidget=Safe; Safe->AddChild(Canvas);
    auto* Body=WidgetTree->ConstructWidget<UVerticalBox>();
    auto* Frame=FOGNativeUiStyle::Surface(*WidgetTree,Body,EOGNativeSurface::Panel);
    auto* Slot=Canvas->AddChildToCanvas(Frame);
    Slot->SetAnchors(FAnchors(.04f,.62f,.96f,.96f)); Slot->SetOffsets(FMargin(0));
    const auto Text=[&](EOGNativeTextRole Role)
    {
        auto* T=WidgetTree->ConstructWidget<UTextBlock>();
        FOGNativeUiStyle::StyleText(*T,Role);
        Body->AddChildToVerticalBox(T)->SetPadding(FMargin(20,5)); return T;
    };
    TitleText=Text(EOGNativeTextRole::Caption);
    SpeakerText=Text(EOGNativeTextRole::Heading);
    auto* Scroll=WidgetTree->ConstructWidget<UScrollBox>();
    auto* LineSlot=Body->AddChildToVerticalBox(Scroll); LineSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    LineText=WidgetTree->ConstructWidget<UTextBlock>();
    FOGNativeUiStyle::StyleText(*LineText,EOGNativeTextRole::Body);
    Scroll->AddChild(LineText); LineText->SetMargin(FMargin(20,8));
    auto* Actions=WidgetTree->ConstructWidget<UHorizontalBox>();
    Body->AddChildToVerticalBox(Actions)->SetPadding(FMargin(12,8));
    const auto Button=[&](const FString& Caption,UTextBlock*& Label)
    {
        auto* B=WidgetTree->ConstructWidget<UButton>(); FOGNativeUiStyle::SkinButton(*B);
        Label=WidgetTree->ConstructWidget<UTextBlock>();
        FOGNativeUiStyle::StyleText(*Label,EOGNativeTextRole::Caption,true);
        Label->SetText(FText::FromString(Caption)); Label->SetJustification(ETextJustify::Center);
        auto* Size=WidgetTree->ConstructWidget<USizeBox>(); Size->SetMinDesiredHeight(48);
        Size->AddChild(Label); B->AddChild(Size);
        Actions->AddChildToHorizontalBox(FOGNativeUiStyle::Surface(*WidgetTree,B,EOGNativeSurface::Action))
            ->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        return B;
    };
    UTextBlock* Label=nullptr;
    Button(TEXT("PAUSE"),Label)->OnClicked.AddDynamic(this,&ThisClass::Pause); PauseText=Label;
    Button(TEXT("CONTINUE"),Label)->OnClicked.AddDynamic(this,&ThisClass::Next); NextText=Label;
    Button(TEXT("CLOSE"),Label)->OnClicked.AddDynamic(this,&ThisClass::Dismiss);
}
void UOGNativeDiscourseWidget::Present(UOGNativeNarrativePresenter* Source,const FString& Title,
    const FString& Speaker,const FString& Text,bool Last)
{
    Presenter=Source; bPaused=false;
    if (TitleText) TitleText->SetText(FText::FromString(Title));
    if (SpeakerText) { SpeakerText->SetText(FText::FromString(Speaker)); SpeakerText->SetVisibility(Speaker.IsEmpty()?ESlateVisibility::Collapsed:ESlateVisibility::HitTestInvisible); }
    if (LineText) LineText->SetText(FText::FromString(Text));
    if (NextText) NextText->SetText(Last?NSLOCTEXT("NoWorld","DiscourseFinish","FINISH"):NSLOCTEXT("NoWorld","DiscourseContinue","CONTINUE"));
    if (PauseText) PauseText->SetText(NSLOCTEXT("NoWorld","DiscoursePause","PAUSE"));
}
void UOGNativeDiscourseWidget::Next() { if (Presenter.IsValid()) Presenter->NextLine(); }
void UOGNativeDiscourseWidget::Dismiss() { if (Presenter.IsValid()) Presenter->DismissDocument(); }
void UOGNativeDiscourseWidget::Pause()
{
    bPaused=!bPaused;
    if (Presenter.IsValid()) Presenter->PausePresentation(bPaused);
    if (PauseText) PauseText->SetText(bPaused?NSLOCTEXT("NoWorld","DiscourseResume","RESUME"):NSLOCTEXT("NoWorld","DiscoursePause","PAUSE"));
}
FReply UOGNativeDiscourseWidget::NativeOnKeyDown(const FGeometry& G,const FKeyEvent& E)
{
    if (E.GetKey()==EKeys::Escape || E.GetKey()==EKeys::Gamepad_FaceButton_Right) { Dismiss(); return FReply::Handled(); }
    if (E.GetKey()==EKeys::Enter || E.GetKey()==EKeys::Gamepad_FaceButton_Bottom) { Next(); return FReply::Handled(); }
    return Super::NativeOnKeyDown(G,E);
}
