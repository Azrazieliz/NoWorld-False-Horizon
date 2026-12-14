#include "UI/OGMobileSettingsOverlay.h"
#include "UI/OGNativeBattleWidget.h"
#include "World/OGStartingRegionPresentation.h"
#include "World/OGWorldExplorationPoint.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Overlay.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "GameFramework/PlayerController.h"
#include "UI/OGNativeUiStyle.h"

namespace
{
bool SameVisibleExplorationTerm(const FOGExplorationFocus& A,const FOGExplorationFocus& B)
{
    return A.ReviewStep>0 && A.ReviewStep==B.ReviewStep && A.bFinalStep==B.bFinalStep &&
        !A.ReviewLine.IsEmpty() && A.ReviewLine.Equals(B.ReviewLine,ESearchCase::CaseSensitive) && A.SameContact(B);
}
}

void UOGMobileSettingsOverlay::BuildManualReview()
{
    if (!SafeCanvas || !WidgetTree || ReviewFrame) return;
    auto* Card=WidgetTree->ConstructWidget<UBorder>();
    Card->SetBrushColor(FLinearColor(.009f,.008f,.019f,.97f));
    Card->SetPadding(FMargin(14.f,10.f));
    ReviewFrame=FOGNativeUiStyle::Surface(*WidgetTree,Card,EOGNativeSurface::Panel);
    ReviewPlacement=SafeCanvas->AddChildToCanvas(ReviewFrame);
    ReviewPlacement->SetAnchors(FAnchors(.10f,.26f,.90f,.64f));
    ReviewPlacement->SetOffsets(FMargin(0.f));
    ReviewPlacement->SetZOrder(3);
    auto* Column=WidgetTree->ConstructWidget<UVerticalBox>();
    Card->AddChild(Column);
    ReviewScroll=WidgetTree->ConstructWidget<UScrollBox>();
    Column->AddChildToVerticalBox(ReviewScroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    ReviewMessage=WidgetTree->ConstructWidget<UTextBlock>();
    FOGNativeUiStyle::StyleText(*ReviewMessage,EOGNativeTextRole::Body,true);
    ReviewMessage->SetAutoWrapText(true);
    ReviewMessage->SetWrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
    ReviewMessage->SetVisibility(ESlateVisibility::HitTestInvisible);
    ReviewScroll->AddChild(ReviewMessage);
    auto* Buttons=WidgetTree->ConstructWidget<UHorizontalBox>();
    Column->AddChildToVerticalBox(Buttons)->SetPadding(FMargin(0,8,0,0));
    auto Add=[&](bool bCancel)
    {
        auto* Button=WidgetTree->ConstructWidget<UButton>();
        FOGNativeUiStyle::SkinButton(*Button);
        Button->SetTouchMethod(EButtonTouchMethod::PreciseTap);
        auto* Text=WidgetTree->ConstructWidget<UTextBlock>();
        FOGNativeUiStyle::StyleText(*Text,EOGNativeTextRole::Body,true);
        Text->SetJustification(ETextJustify::Center);
        Text->SetVisibility(ESlateVisibility::HitTestInvisible);
        auto* Size=WidgetTree->ConstructWidget<USizeBox>(); Size->SetMinDesiredHeight(48.f);
        Size->AddChild(Text); Button->AddChild(Size);
        if (bCancel)
        {
            Text->SetText(NSLOCTEXT("OGField","CancelReview","Cancel"));
            Button->OnPressed.AddDynamic(this,&ThisClass::PressCancel);
            Button->OnClicked.AddDynamic(this,&ThisClass::CancelReview);
        }
        else
        {
            ReviewButtonLabel=Text;
            Button->OnPressed.AddDynamic(this,&ThisClass::PressContinue);
            Button->OnClicked.AddDynamic(this,&ThisClass::ContinueReview);
        }
        auto* Cell=Buttons->AddChildToHorizontalBox(FOGNativeUiStyle::Surface(*WidgetTree,Button,
            bCancel?EOGNativeSurface::Action:EOGNativeSurface::PrimaryAction));
        Cell->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        Cell->SetPadding(FMargin(bCancel?0.f:4.f,0.f,bCancel?4.f:0.f,0.f));
    };
    Add(true); Add(false);
    HideManualReview();
}

bool UOGMobileSettingsOverlay::ShowManualReview(const FOGExplorationFocus& Focus,const FString& Prompt)
{
    if (!ReviewFrame || !IsInViewport() || !IsVisible() || Prompt.IsEmpty() ||
        !Focus.Point.IsValid() || Focus.ReviewStep<=0 || Focus.ReviewLine.IsEmpty()) return false;
    if (!SameVisibleExplorationTerm(CurrentReview,Focus) || Prompt!=ReviewTitle)
    {
        CurrentReview=Focus;
        PressedReview={};
        ReviewTitle=Prompt;
        ReviewMessage->SetText(FText::FromString(Prompt+TEXT("\n")+Focus.ReviewLine));
        ReviewButtonLabel->SetText(Focus.bFinalStep?NSLOCTEXT("OGField","Commit","Confirm"):
            NSLOCTEXT("OGField","NextTerm","Next"));
        ReviewScroll->SetScrollOffset(0.f);
        ReviewFrame->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    }
    return true;
}

void UOGMobileSettingsOverlay::HideManualReview()
{
    if (ReviewFrame) ReviewFrame->SetVisibility(ESlateVisibility::Collapsed);
    if (ReviewMessage && !ReviewMessage->GetText().IsEmpty()) ReviewMessage->SetText(FText::GetEmpty());
    ReviewTitle.Reset();
    CurrentReview={}; PressedReview={};
}

bool UOGMobileSettingsOverlay::CoversReviewPoint(const FVector2D& NormalizedPoint) const
{
    if (!ReviewFrame || !ReviewFrame->IsVisible() || !IsInViewport() || CurrentReview.ReviewStep<=0) return false;
    const auto& Root=GetCachedGeometry();
    const auto& Bounds=ReviewFrame->GetCachedGeometry();
    const FVector2D Size=Bounds.GetLocalSize();
    if (Size.X<=0. || Size.Y<=0.) return true; // wait for first layout, never rotate underneath
    const FVector2D OuterSize=Root.GetLocalSize();
    return Bounds.IsUnderLocation(Root.LocalToAbsolute(OuterSize*NormalizedPoint));
}

void UOGMobileSettingsOverlay::PressContinue() { PressedReview=CurrentReview; bPressedCancel=false; }
void UOGMobileSettingsOverlay::PressCancel() { PressedReview=CurrentReview; bPressedCancel=true; }
void UOGMobileSettingsOverlay::CancelReview() { SubmitReview(true); }
void UOGMobileSettingsOverlay::ContinueReview() { SubmitReview(false); }

void UOGMobileSettingsOverlay::SubmitReview(bool bCancel)
{
    if (bCancel!=bPressedCancel || !IsInViewport() || !ReviewFrame || !ReviewFrame->IsVisible() ||
        !SameVisibleExplorationTerm(PressedReview,CurrentReview)) return;
    const auto Focus=PressedReview;
    PressedReview={};
    auto* PC=GetOwningPlayer();
    if (auto* HUD=PC?Cast<AOGWorldPresentationHud>(PC->GetHUD()):nullptr)
        HUD->SubmitFieldReview(Focus,bCancel);
}

bool AOGWorldPresentationHud::CoversFieldReview(const FVector2D& NormalizedPoint) const
{
    if (NativeBattleWidget && NativeBattleWidget->CoversCombatPoint(NormalizedPoint)) return true;
    return ReviewedExploration.ReviewStep>0 && MobileSettingsOverlay &&
        MobileSettingsOverlay->CoversReviewPoint(NormalizedPoint);
}

bool AOGWorldPresentationHud::CancelFieldReview()
{
    if (ReviewedExploration.ReviewStep<=0) return false;
    const auto Previous=ReviewedExploration;
    ReviewedExploration={};
    if (MobileSettingsOverlay) MobileSettingsOverlay->HideManualReview();
    if (auto* Point=Previous.Point.Get()) Point->CancelManualFocus(Previous);
    return true;
}

void AOGWorldPresentationHud::UpdateFieldReview(AOGWorldPrototypeCharacter* Character)
{
    if (ReviewedExploration.ReviewStep>0 && !SameVisibleExplorationTerm(ReviewedExploration,PresentedExploration))
        CancelFieldReview();
    if (PresentedExploration.ReviewStep<=0) return;
    ReviewedExploration=PresentedExploration;
    if (IsValid(Character) && Character==PresentedContextPawn.Get() && PlayerOwner &&
        Character==PlayerOwner->GetPawn() && Character->IsFoundationWorldInputAllowed() && !HasPlayerHistory() &&
        FoundationSurface==TEXT("world") && MobileSettingsOverlay &&
        MobileSettingsOverlay->ShowManualReview(ReviewedExploration,ExplorationPrompt)) return;
    // Never leave an invisible confirmation armed behind another menu, a
    // lost contact, a failed widget build, a backgrounded app or a replacement body.
    CancelFieldReview();
}

void AOGWorldPresentationHud::SubmitFieldReview(const FOGExplorationFocus& Presented,bool bCancel)
{
    if (!SameVisibleExplorationTerm(ReviewedExploration,Presented)) return;
    if (bCancel) { CancelFieldReview(); return; }
    auto* Character=PresentedContextPawn.Get();
    if (!Character || !PlayerOwner || PlayerOwner->GetPawn()!=Character ||
        FoundationSurface!=TEXT("world") || !Character->IsFoundationWorldInputAllowed() || HasPlayerHistory() ||
        !SameVisibleExplorationTerm(Presented,PresentedExploration))
    { CancelFieldReview(); return; }
    AdvanceFieldReview(*Character,Presented);
}

void AOGWorldPresentationHud::AdvanceFieldReview(AOGWorldPrototypeCharacter& Character,
    const FOGExplorationFocus& Presented)
{
    // Consume this exact button before re-entering the owner. Its contact,
    // revision, cost, timing, conditions and admission are checked there again.
    const auto Before=Presented;
    ReviewedExploration={}; PresentedExploration={};
    if (MobileSettingsOverlay) MobileSettingsOverlay->HideManualReview();
    Character.TriggerExplorationFromHud(Before);
    if (!IsValid(&Character) || !PlayerOwner || PlayerOwner->GetPawn()!=&Character) return;
    FOGExplorationFocus Next;
    const FString Prompt=Character.ReadExplorationPrompt(Next);
    if (!Prompt.IsEmpty() && Next.ReviewStep>0 && Before.SameContact(Next))
    {
        PresentedExploration=Next; ExplorationPrompt=Prompt;
        UpdateFieldReview(&Character);
    }
    else if (auto* Point=Before.Point.Get()) Point->CancelManualFocus(Before);
}
