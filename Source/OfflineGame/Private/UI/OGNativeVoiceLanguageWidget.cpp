#include "UI/OGNativeVoiceLanguageWidget.h"
#include "UI/OGNativeUiStyle.h"
#include "Runtime/OGNarrativePresentation.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "Content/OGDefinitionLibrary.h"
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
#include "Internationalization/Culture.h"
#include "Internationalization/Internationalization.h"
#include "InputCoreTypes.h"

namespace
{
FString LanguageName(FName Language)
{
    const auto Culture=FInternationalization::Get().GetCulture(Language.ToString());
    return Culture.IsValid()?Culture->GetNativeName():Language.ToString();
}
}
void UOGVoiceLanguageButton::Invoke() { if (Panel) Panel->Invoke(Index,Generation); }
void UOGNativeVoiceLanguageWidget::NativeOnInitialized()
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
void UOGNativeVoiceLanguageWidget::Open() { Feedback.Reset(); Rebuild(); SetKeyboardFocus(); }
void UOGNativeVoiceLanguageWidget::Text(const FString& Value,bool Heading)
{
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Value));
    FOGNativeUiStyle::StyleText(*Label,Heading?EOGNativeTextRole::Heading:EOGNativeTextRole::Body);
    Body->AddChildToVerticalBox(Label)->SetPadding(FMargin(0,7));
}
void UOGNativeVoiceLanguageWidget::Button(const FString& Caption,int32 Index)
{
    auto* Control=WidgetTree->ConstructWidget<UOGVoiceLanguageButton>(); Control->Panel=this;
    Control->Index=Index; Control->Generation=Generation; FOGNativeUiStyle::SkinButton(*Control);
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Caption));
    FOGNativeUiStyle::StyleText(*Label,EOGNativeTextRole::Body,true); Label->SetJustification(ETextJustify::Center);
    auto* Size=WidgetTree->ConstructWidget<USizeBox>(); Size->SetMinDesiredHeight(48); Size->AddChild(Label); Control->AddChild(Size);
    Control->OnClicked.AddDynamic(Control,&UOGVoiceLanguageButton::Invoke);
    Body->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Control,EOGNativeSurface::Action))->SetPadding(FMargin(0,4));
}
void UOGNativeVoiceLanguageWidget::Rebuild()
{
    if (!Body) return; ++Generation; Body->ClearChildren(); Languages.Reset();
    FOGPlayerProfileSettings Profile; FString Error;
    const bool Readable=FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,Error);
    Selected=Profile.VoiceLanguage.IsNone()?FName(TEXT("ja")):Profile.VoiceLanguage;
    Text(TEXT("VOICE LANGUAGE"),true); Button(TEXT("CLOSE"),INDEX_NONE);
    Text(TEXT("Japanese is the default. A line uses a recording in your chosen language when one is available. Its text remains readable."));
    if (!Readable) { Text(TEXT("Your presentation preferences could not be read. Close this panel and try again.")); return; }
    TSet<FName> Recorded;
    if (auto* Library=UOGDefinitionLibrary::Get())
    {
        TArray<UDataAsset*> Sources;
        Library->List(UOGNarrativePresentationDefinition::SystemId(),UOGNarrativePresentationDefinition::StaticClass(),Sources);
        for (auto* Source:Sources) if (const auto* Definition=Cast<UOGNarrativePresentationDefinition>(Source))
            if (Definition->ValidateDefinition(Error)) for (const auto& Cue:Definition->Cues)
                if (Cue.Voice.Sound || !Cue.Voice.SoftSound.IsNull()) Recorded.Add(Cue.SpokenLanguage);
    }
    Languages=Recorded.Array(); Languages.AddUnique(TEXT("ja")); Languages.AddUnique(Selected);
    Languages.Sort([](FName A,FName B)
    {
        if (A==FName(TEXT("ja"))) return B!=A;
        if (B==FName(TEXT("ja"))) return false;
        return LanguageName(A)<LanguageName(B);
    });
    for (int32 I=0;I<Languages.Num();++I)
    {
        const FName Language=Languages[I];
        FString Label=LanguageName(Language);
        if (Language==Selected) Label+=TEXT(" · selected");
        if (!Recorded.Contains(Language)) Label+=TEXT(" · recordings not installed");
        Button(Label,I);
    }
    Text(TEXT("Changing language stops the current voice. The next line uses the new preference. Voice volume is set in Audio settings."));
    if (!Feedback.IsEmpty()) Text(Feedback);
}
void UOGNativeVoiceLanguageWidget::Invoke(int32 Index,uint64 Serial)
{
    if (Serial!=Generation || !IsInViewport() || !IsVisible()) return;
    if (Index==INDEX_NONE) { RemoveFromParent(); return; }
    if (!Languages.IsValidIndex(Index)) return;
    const FName Chosen=Languages[Index]; FOGPlayerProfileSettings Profile; FString Error;
    if (!FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,Error))
    { Feedback=TEXT("Your presentation preferences could not be read."); Rebuild(); return; }
    Profile.VoiceLanguage=Chosen;
    Feedback=FOGPlayerProfileSettingsService::Save(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,Error)
        ?TEXT("Voice preference saved."):TEXT("The voice preference could not be saved. Please try again.");
    Rebuild();
}
FReply UOGNativeVoiceLanguageWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key)
{
    if (Key.GetKey()==EKeys::Escape || Key.GetKey()==EKeys::Android_Back || Key.GetKey()==EKeys::Gamepad_FaceButton_Right)
    { if (!Key.IsRepeat()) RemoveFromParent(); return FReply::Handled(); }
    return Super::NativeOnKeyDown(Geometry,Key);
}
