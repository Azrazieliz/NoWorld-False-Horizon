#include "UI/OGNativeWorldHistoryWidget.h"
#include "UI/OGNativeUiStyle.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Overlay.h"
#include "Components/SafeZone.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "InputCoreTypes.h"
#include "Misc/LexFromString.h"

void UOGWorldHistoryActionButton::Invoke() { if (Panel) Panel->Invoke(Action,Generation); }
void UOGNativeWorldHistoryWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized(); SetIsFocusable(true);
    auto* Safe=WidgetTree->ConstructWidget<USafeZone>(); WidgetTree->RootWidget=Safe;
    auto* Canvas=WidgetTree->ConstructWidget<UCanvasPanel>(); Safe->AddChild(Canvas);
    auto* Backdrop=WidgetTree->ConstructWidget<UBorder>(); Backdrop->SetBrushColor(FLinearColor(.008f,.009f,.018f,.97f));
    auto* Slot=Canvas->AddChildToCanvas(Backdrop); Slot->SetAnchors(FAnchors(0,0,1,1)); Slot->SetOffsets(FMargin(0));
    auto* Scroll=WidgetTree->ConstructWidget<UScrollBox>(); Body=WidgetTree->ConstructWidget<UVerticalBox>(); Scroll->AddChild(Body);
    auto* Margin=WidgetTree->ConstructWidget<UBorder>(); Margin->SetBrushColor(FLinearColor::Transparent);
    Margin->SetPadding(FMargin(22)); Margin->AddChild(Scroll);
    Slot=Canvas->AddChildToCanvas(FOGNativeUiStyle::Surface(*WidgetTree,Margin,EOGNativeSurface::Panel));
    Slot->SetAnchors(FAnchors(.04f,.04f,.96f,.96f)); Slot->SetOffsets(FMargin(0));
}
void UOGNativeWorldHistoryWidget::NativeDestruct()
{ Reader.Reset(); ++Generation; Super::NativeDestruct(); }
void UOGNativeWorldHistoryWidget::Open()
{
    Reader.Reset(); Before={}; Next={}; Back.Reset(); Rows.Reset(); Feedback.Reset(); FString Error;
    if (!FOGWorldHistoryService::List(Histories,Error)) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("recovery"),Error).ToString();
    Rebuild(); SetKeyboardFocus();
}
void UOGNativeWorldHistoryWidget::Text(const FString& Value,bool Heading)
{
    if (Value.IsEmpty()) return;
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Value));
    FOGNativeUiStyle::StyleText(*Label,Heading?EOGNativeTextRole::Heading:EOGNativeTextRole::Body);
    Body->AddChildToVerticalBox(Label)->SetPadding(FMargin(0,7));
}
void UOGNativeWorldHistoryWidget::Button(const FString& Caption,const FString& Action)
{
    auto* Control=WidgetTree->ConstructWidget<UOGWorldHistoryActionButton>(); Control->Panel=this;
    Control->SetTouchMethod(EButtonTouchMethod::PreciseTap);
    Control->Action=Action; Control->Generation=Generation; FOGNativeUiStyle::SkinButton(*Control);
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Caption));
    FOGNativeUiStyle::StyleText(*Label,EOGNativeTextRole::Body,true); Label->SetJustification(ETextJustify::Center);
    auto* Size=WidgetTree->ConstructWidget<USizeBox>(); Size->SetMinDesiredHeight(48); Size->AddChild(Label); Control->AddChild(Size);
    Control->OnClicked.AddDynamic(Control,&UOGWorldHistoryActionButton::Invoke);
    Body->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Control,EOGNativeSurface::Action))->SetPadding(FMargin(0,4));
}
void UOGNativeWorldHistoryWidget::ReadPage()
{
    Rows.Reset(); Next={}; FString Error;
    if (!Reader || !FOGNativeRecordsPresentation::ReadChroniclePage(*Reader,Current.RulerId,Current.WorldTick,
        Before,FOGNativeRecordsQuery(),Rows,Next,Error))
        Feedback=FOGNativeUiStyle::ActionFailure(TEXT("recovery"),Error).ToString();
}
void UOGNativeWorldHistoryWidget::Rebuild()
{
    if (!Body) return; ++Generation; Body->ClearChildren();
    Text(TEXT("CONCLUDED WORLDS"),true); Button(TEXT("CLOSE"),TEXT("close"));
    Text(TEXT("These Chronicles preserve ended lives. Reading a history leaves it unchanged. Backup restoration and battle replay remain separate actions."));
    if (!Feedback.IsEmpty()) Text(Feedback);
    if (!Reader)
    {
        if (Histories.IsEmpty()) Text(TEXT("No concluded World has been preserved here yet."));
        for (int32 I=0;I<Histories.Num();++I)
        {
            FDateTime Created; FDateTime::ParseIso8601(*Histories[I].CreatedUtc,Created);
            Button(TEXT("Chronicle · ")+Created.ToString(TEXT("%Y-%m-%d %H:%M UTC")),TEXT("open:")+LexToString(I));
        }
        return;
    }
    Button(TEXT("ALL CONCLUDED WORLDS"),TEXT("list"));
    if (!Back.IsEmpty()) Button(TEXT("NEWER"),TEXT("newer"));
    if (Rows.IsEmpty()) Text(TEXT("No personal Chronicle entries are available on this page."));
    for (const auto& Row:Rows)
    { Text(Row.Title,true); Text(Row.Body); if (!Row.Subject.IsEmpty()) Text(Row.Subject); }
    if (Next.EventId.IsValid()) Button(TEXT("OLDER"),TEXT("older"));
}
void UOGNativeWorldHistoryWidget::Invoke(const FString& Action,uint64 Serial)
{
    if (Serial!=Generation || !IsVisible() || !IsInViewport()) return;
    if (Action==TEXT("close")) { RemoveFromParent(); return; }
    if (Action==TEXT("list")) { Open(); return; }
    if (Action.StartsWith(TEXT("open:")))
    {
        int32 Index=INDEX_NONE; FString Error;
        if (!LexTryParseString(Index,*Action.Mid(5)) || !Histories.IsValidIndex(Index)) return;
        const FString Id=Histories[Index].ArchiveId;
        if (!FOGWorldHistoryService::Open(Id,Current,Reader,Error))
        { Feedback=FOGNativeUiStyle::ActionFailure(TEXT("recovery"),Error).ToString(); Rebuild(); return; }
        Before={}; Next={}; Back.Reset(); Feedback.Reset(); ReadPage();
    }
    else if (Action==TEXT("older") && Reader && Next.EventId.IsValid())
    { Back.Add(Before); Before=Next; ReadPage(); }
    else if (Action==TEXT("newer") && Reader && !Back.IsEmpty())
    { Before=Back.Pop(); ReadPage(); }
    else return;
    Rebuild();
}
void UOGNativeWorldHistoryWidget::HandleBack()
{
    if (!IsInViewport() || !IsVisible()) return;
    if (Reader) Open();
    else RemoveFromParent();
}

FReply UOGNativeWorldHistoryWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key)
{
    if (Key.GetKey()==EKeys::Escape || Key.GetKey()==EKeys::Android_Back || Key.GetKey()==EKeys::Gamepad_FaceButton_Right)
    { if (!Key.IsRepeat()) HandleBack(); return FReply::Handled(); }
    return Super::NativeOnKeyDown(Geometry,Key);
}
