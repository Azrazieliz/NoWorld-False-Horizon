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

void UOGDiscourseChoiceButton::Invoke() { if (Panel) Panel->InvokeChoice(ChoiceId,Action,Generation); }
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
    ChoiceBody=WidgetTree->ConstructWidget<UVerticalBox>(); Scroll->AddChild(ChoiceBody);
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
    ++ChoiceGeneration; if (ChoiceBody) ChoiceBody->ClearChildren();
    if (TitleText) TitleText->SetText(FText::FromString(Title));
    if (SpeakerText) { SpeakerText->SetText(FText::FromString(Speaker)); SpeakerText->SetVisibility(Speaker.IsEmpty()?ESlateVisibility::Collapsed:ESlateVisibility::HitTestInvisible); }
    if (LineText) LineText->SetText(FText::FromString(Text));
    if (NextText) NextText->SetText(Last?NSLOCTEXT("NoWorld","DiscourseFinish","FINISH"):NSLOCTEXT("NoWorld","DiscourseContinue","CONTINUE"));
    if (PauseText) PauseText->SetText(NSLOCTEXT("NoWorld","DiscoursePause","PAUSE"));
}
void UOGNativeDiscourseWidget::ChoiceText(const FString& Value,bool Heading)
{
    if (!ChoiceBody || Value.IsEmpty()) return;
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Value));
    FOGNativeUiStyle::StyleText(*Label,Heading?EOGNativeTextRole::Heading:EOGNativeTextRole::Body);
    ChoiceBody->AddChildToVerticalBox(Label)->SetPadding(FMargin(20,6));
}
void UOGNativeDiscourseWidget::ChoiceButton(const FString& Label,const FString& Id,int32 Action)
{
    auto* Button=WidgetTree->ConstructWidget<UOGDiscourseChoiceButton>();
    Button->Panel=this; Button->ChoiceId=Id; Button->Action=Action; Button->Generation=ChoiceGeneration;
    FOGNativeUiStyle::SkinButton(*Button);
    auto* Text=WidgetTree->ConstructWidget<UTextBlock>(); Text->SetText(FText::FromString(Label));
    FOGNativeUiStyle::StyleText(*Text,EOGNativeTextRole::Body,true); Text->SetJustification(ETextJustify::Center);
    auto* Size=WidgetTree->ConstructWidget<USizeBox>(); Size->SetMinDesiredHeight(48); Size->AddChild(Text); Button->AddChild(Size);
    Button->OnClicked.AddDynamic(Button,&UOGDiscourseChoiceButton::Invoke);
    ChoiceBody->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Button,EOGNativeSurface::Action))
        ->SetPadding(FMargin(16,4));
}
void UOGNativeDiscourseWidget::PresentChoices(const FOGAuthoredNarrativeLine& Line,const FString& Feedback)
{
    if (!ChoiceBody) return; ++ChoiceGeneration; ChoiceBody->ClearChildren();
    if (!Line.SelectedChoiceId.IsEmpty())
    {
        const auto* Selected=Line.Choices.FindByPredicate([&](const auto& Choice){return Choice.ChoiceId==Line.SelectedChoiceId;});
        ChoiceText(TEXT("YOUR CHOICE"),true);
        ChoiceText(Selected?Selected->Text:TEXT("This decision has been recorded."));
    }
    else for (const auto& Choice:Line.Choices) ChoiceButton(Choice.Text,Choice.ChoiceId,0);
    ChoiceText(Feedback);
}
void UOGNativeDiscourseWidget::PresentChoiceReview(const FString& Label,const FOGNarrativePreview& Preview,bool CanConfirm)
{
    if (!ChoiceBody) return; ++ChoiceGeneration; ChoiceBody->ClearChildren();
    ChoiceText(Label,true);
    for (const auto& Resource:Preview.Resources)
    {
        if (Resource.Cost==0 && Resource.Reward==0) continue;
        const FString Name=Resource.DisplayName.IsEmpty()?TEXT("Resource"):Resource.DisplayName;
        ChoiceText(FString::Printf(TEXT("%s · %s → %s"),*Name,*FText::AsNumber(Resource.BalanceBefore).ToString(),
            *FText::AsNumber(Resource.BalanceAfter).ToString()));
        if (Resource.Cost>0) ChoiceText(TEXT("Cost: ")+FText::AsNumber(Resource.Cost).ToString());
        if (Resource.Reward>0) ChoiceText(TEXT("Received: ")+FText::AsNumber(Resource.Reward).ToString());
    }
    if (CanConfirm) ChoiceButton(TEXT("CONFIRM CHOICE"),FString(),1);
    else ChoiceText(TEXT("This choice is not available in the current situation."));
    ChoiceButton(TEXT("BACK TO CHOICES"),FString(),2);
}
void UOGNativeDiscourseWidget::InvokeChoice(const FString& Choice,int32 Action,uint64 Serial)
{
    if (Serial!=ChoiceGeneration || !Presenter.IsValid()) return;
    if (Action==0) Presenter->ReviewAuthoredChoice(Choice);
    else if (Action==1) Presenter->ConfirmAuthoredChoice();
    else if (Action==2) Presenter->CancelAuthoredChoiceReview();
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
    if (E.GetKey()==EKeys::Escape || E.GetKey()==EKeys::Android_Back || E.GetKey()==EKeys::Gamepad_FaceButton_Right) { Dismiss(); return FReply::Handled(); }
    if (E.GetKey()==EKeys::Enter || E.GetKey()==EKeys::Gamepad_FaceButton_Bottom) { Next(); return FReply::Handled(); }
    return Super::NativeOnKeyDown(G,E);
}
