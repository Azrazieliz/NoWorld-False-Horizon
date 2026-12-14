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
FText FOGNativeUiStyle::ActivityStatus(const FOGPlayerActivityStatus& Status)
{
    switch (Status.State)
    {
    case EOGPlayerActivityStatus::Selecting:
        return FText::Format(NSLOCTEXT("NoWorld","ActivitySelecting","Choose an activity and nearby companions. {0} selected."), FText::AsNumber(Status.ParticipantCount));
    case EOGPlayerActivityStatus::Ready:
        return NSLOCTEXT("NoWorld","ActivityReady","Choose your next action. The world continues around you.");
    case EOGPlayerActivityStatus::Active:
        return Status.bPrivacyPresentation ? NSLOCTEXT("NoWorld","ActivityPrivate","Your activity continues with privacy presentation enabled.") :
            NSLOCTEXT("NoWorld","ActivityActive","Your activity is in progress. You can arrange the next action or leave.");
    case EOGPlayerActivityStatus::Paused:
        return NSLOCTEXT("NoWorld","ActivityPaused","The activity is paused. Change its pace to continue; the world is still moving.");
    case EOGPlayerActivityStatus::Completed:
        return NSLOCTEXT("NoWorld","ActivityCompleted","The activity has ended. You can continue your journey.");
    case EOGPlayerActivityStatus::Loading:
        return NSLOCTEXT("NoWorld","ActivityLoading","Your world is still opening. Return here when your character is ready.");
    case EOGPlayerActivityStatus::MissingContent:
        return NSLOCTEXT("NoWorld","ActivityMissingContent","This activity needs content that is not available. Restore it in your Content Library or choose another activity.");
    case EOGPlayerActivityStatus::ParticipantsUnavailable:
        return NSLOCTEXT("NoWorld","ActivityParticipantsUnavailable","A companion is no longer available here. Find nearby characters and choose the participants again.");
    case EOGPlayerActivityStatus::RequirementsChanged:
        return NSLOCTEXT("NoWorld","ActivityRequirementsChanged","The selected action could not proceed in the current circumstances. Check the activity and participants, then choose again.");
    case EOGPlayerActivityStatus::ControlUnavailable:
        return NSLOCTEXT("NoWorld","ActivityControlUnavailable","You cannot join this activity from your current character. Return to your own character and try again.");
    case EOGPlayerActivityStatus::SavePending:
        return NSLOCTEXT("NoWorld","ActivitySavePending","Your activity is waiting to be saved. Stay here while it recovers; it has not finished yet.");
    case EOGPlayerActivityStatus::Interrupted:
        return NSLOCTEXT("NoWorld","ActivityInterrupted","The activity was interrupted. You can resume it when its participants and surroundings are available.");
    default:
        return NSLOCTEXT("NoWorld","ActivityUnavailable","This activity is unavailable right now. Return to your journey and try again when circumstances change.");
    }
}

FText FOGNativeUiStyle::ActionFailure(FName Context,const FString& Diagnostic)
{
    if (Diagnostic.IsEmpty()) return FText::GetEmpty();
    UE_LOG(LogTemp,Warning,TEXT("Player action [%s]: %s"),*Context.ToString(),*Diagnostic);
    if (Context==TEXT("world")) return NSLOCTEXT("NoWorld","WorldEntryUnavailable",
        "This journey cannot begin yet. Check the selected character and installed World content, then try again.");
    if (Context==TEXT("missing-ruler")) return NSLOCTEXT("NoWorld","NoLocalRuler",
        "No Ruler was found in this world. Create one to begin, or use Recovery if you expected a saved journey.");
    if (Context==TEXT("create-ruler")) return NSLOCTEXT("NoWorld","CreateRulerUnavailable",
        "Your Ruler could not be opened. Try Continue first. If the world is unavailable, check Recovery.");
    if (Context==TEXT("history")) return NSLOCTEXT("NoWorld","HistoryReaderUnavailable",
        "This history could not be opened. Return to Records to try again.");
    if (Context==TEXT("recovery")) return NSLOCTEXT("NoWorld","RecoveryUnavailable",
        "Your world could not be opened. Open Recovery to choose an available backup or restore missing content.");
    if (Context==TEXT("content")) return NSLOCTEXT("NoWorld","ContentUnavailable",
        "This content could not be changed. Check its requirements and whether it is currently in use, then try again.");
    if (Context==TEXT("combat")) return NSLOCTEXT("NoWorld","CombatUnavailable",
        "This action is unavailable right now. Check the target, available abilities and current encounter.");
    if (Context==TEXT("acquisition")) return NSLOCTEXT("NoWorld","AcquisitionUnavailable",
        "Acquisition could not proceed. Check the banner, tickets, currency and access, then review the draw again.");
    if (Context==TEXT("control-saved")) return NSLOCTEXT("NoWorld","CharacterControlSaved",
        "Your character selection was saved. Reopen inventory to refresh equipment.");
    if (Context==TEXT("control")) return NSLOCTEXT("NoWorld","CharacterControlUnavailable",
        "This Manifestation is unavailable for World control. Check its current state, lock and assignments.");
    if (Context==TEXT("roster")) return NSLOCTEXT("NoWorld","RosterSettingsUnavailable",
        "Your display choice could not be saved. Check Settings and try again.");
    if (Context==TEXT("selection-changed")) return NSLOCTEXT("NoWorld","RulerSelectionChanged",
        "Your selection changed. Review the current details before continuing.");
    if (Context==TEXT("appearance-saved")) return NSLOCTEXT("NoWorld","AppearanceSavedRefresh",
        "Your outfit was saved. Reopen Characters to see the updated appearance.");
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
