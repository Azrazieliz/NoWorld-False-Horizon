#include "UI/OGNativeUiStyle.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/TextBlock.h"
#include "Components/EditableTextBox.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Misc/Paths.h"

FSlateFontInfo FOGNativeUiStyle::Typography(EOGNativeTextRole Role,bool Emphasis)
{
    const bool Display=Role==EOGNativeTextRole::Display||Role==EOGNativeTextRole::Title||Role==EOGNativeTextRole::Heading;
    const float Size=Role==EOGNativeTextRole::Display?42.f:Role==EOGNativeTextRole::Title?30.f:
        Role==EOGNativeTextRole::Heading?23.f:Role==EOGNativeTextRole::Caption?14.f:Role==EOGNativeTextRole::Number?21.f:18.f;
    const FString Root=Display?FPaths::ProjectContentDir():FPaths::EngineContentDir();
    return FSlateFontInfo(Root/TEXT("Slate/Fonts")/(Display?
        (Emphasis?TEXT("Cinzel-Bold.ttf"):TEXT("Cinzel-Regular.ttf")):
        (Emphasis?TEXT("Roboto-Bold.ttf"):TEXT("Roboto-Medium.ttf"))),Size);
}
FOGNativeLayoutMetrics FOGNativeUiStyle::Layout(const FVector2D& SafeSize)
{
    FOGNativeLayoutMetrics M;
    M.bWide=SafeSize.X>SafeSize.Y;
    M.Gutter=FMath::Clamp(SafeSize.X*.035f,12.f,32.f);
    M.ContentWidth=FMath::Max(0.f,SafeSize.X-2.f*M.Gutter);
    M.NavigationHeight=M.bWide?68.f:84.f;
    M.ActionHeight=M.bWide?48.f:56.f;
    M.SectionGap=M.Gutter*1.25f;
    return M;
}
void FOGNativeUiStyle::StyleText(UTextBlock& Text,EOGNativeTextRole Role,bool Emphasis)
{
    Text.SetFont(Typography(Role,Emphasis));
    Text.SetColorAndOpacity(FSlateColor(Role==EOGNativeTextRole::Caption?
        FLinearColor(.66f,.68f,.73f,1):FLinearColor(.92f,.92f,.94f,1)));
    Text.SetAutoWrapText(true);
}
void FOGNativeUiStyle::StyleSearch(UEditableTextBox& Search)
{
    FEditableTextBoxStyle Style=Search.GetStyle();
    Style.SetFont(Typography(EOGNativeTextRole::Body));
    Style.SetForegroundColor(FLinearColor(.92f,.92f,.94f,1));
    Style.SetBackgroundImageNormal(FSlateRoundedBoxBrush(FLinearColor(.018f,.021f,.031f,1),3.f,
        FLinearColor(.21f,.23f,.29f,1),1.f));
    Style.SetBackgroundImageHovered(FSlateRoundedBoxBrush(FLinearColor(.025f,.029f,.042f,1),3.f,
        FLinearColor(.40f,.42f,.49f,1),1.f));
    Style.SetBackgroundImageFocused(FSlateRoundedBoxBrush(FLinearColor(.025f,.029f,.042f,1),3.f,
        FLinearColor(.72f,.62f,.44f,1),1.5f));
    Style.SetPadding(FMargin(14.f,12.f));
    Search.SetStyle(Style);
}
FText FOGNativeUiStyle::ActionFailure(FName Context,const FString& Diagnostic)
{
    if (Diagnostic.IsEmpty()) return FText::GetEmpty();
    UE_LOG(LogTemp,Warning,TEXT("Player action [%s]: %s"),*Context.ToString(),*Diagnostic);
    if (Context==TEXT("world")) return NSLOCTEXT("NoWorld","WorldEntryUnavailable",
        "This journey cannot begin yet. Check the selected character and installed World content, then try again.");
    if (Context==TEXT("recovery")) return NSLOCTEXT("NoWorld","RecoveryUnavailable",
        "Your world could not be opened. Open Recovery to choose an available backup or restore missing content.");
    if (Context==TEXT("content")) return NSLOCTEXT("NoWorld","ContentUnavailable",
        "This content could not be changed. Check its requirements and whether it is currently in use, then try again.");
    if (Context==TEXT("appearance")) return NSLOCTEXT("NoWorld","AppearanceUnavailable",
        "This appearance is unavailable for the selected character. Choose a compatible installed appearance.");
    return NSLOCTEXT("NoWorld","ActionUnavailable",
        "This action could not be completed. Review the current requirements and available resources, then try again.");
}
void FOGNativeUiStyle::SkinButton(UButton& Button)
{
    auto Style=Button.GetStyle();
    FSlateBrush Empty; Empty.DrawAs=ESlateBrushDrawType::NoDrawType;
    Style.SetNormal(Empty);Style.SetHovered(Empty);Style.SetPressed(Empty);Style.SetDisabled(Empty);
    Button.SetStyle(Style); Button.SetBackgroundColor(FLinearColor::Transparent);
}
UOverlay* FOGNativeUiStyle::Surface(UWidgetTree& Tree,UWidget* Content,EOGNativeSurface Kind,bool Selected,int32 Sigil)
{
    auto* Layers=Tree.ConstructWidget<UOverlay>();
    auto* Back=Tree.ConstructWidget<UOGGate12GothicChromeWidget>();
    Back->Configure(FLinearColor(.72f,.62f,.44f,1),Sigil,Selected); Back->SetSurface(Kind,true);
    // Back searches its actual sibling control for pressed, focus, disabled and hover state.
    auto* Art=Layers->AddChildToOverlay(Back);Art->SetHorizontalAlignment(HAlign_Fill);Art->SetVerticalAlignment(VAlign_Fill);
    if (Content)
    { auto* Foreground=Layers->AddChildToOverlay(Content); Foreground->SetHorizontalAlignment(HAlign_Fill);Foreground->SetVerticalAlignment(VAlign_Fill); }
    Layers->SetClipping(EWidgetClipping::ClipToBounds);
    return Layers;
}
