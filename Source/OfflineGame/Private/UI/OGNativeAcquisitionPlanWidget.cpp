#include "UI/OGNativeAcquisitionPlanWidget.h"
#include "UI/OGNativeAcquisitionModelWidget.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGNativeUiContent.h"
#include "UI/OGAcquisitionReveal.h"
#include "Runtime/OGPlayerProfileSettings.h"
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
#include "Engine/GameInstance.h"
#include "InputCoreTypes.h"
#include "Misc/CoreDelegates.h"
#include "Misc/LexFromString.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"

namespace
{
bool ExactInteger(const FString& Text,int64 Minimum,int64& Out)
{
    if (Text.IsEmpty()) return false;
    for (TCHAR C:Text) if (C<TEXT('0') || C>TEXT('9')) return false;
    return LexTryParseString(Out,*Text) && Out>=Minimum && LexToString(Out)==Text;
}
FString PlanStatus(const FOGAcquisitionPlanView& Plan,bool Running)
{
    if (Plan.Status==TEXT("active")) return Running?TEXT("Drawing"):TEXT("Ready to continue");
    if (Plan.Status==TEXT("quantity_reached")) return TEXT("Quantity reached");
    if (Plan.Status==TEXT("target_reached")) return TEXT("Target reached");
    if (Plan.Status==TEXT("budget_reached")) return TEXT("Spending limit reached");
    if (Plan.Status==TEXT("unavailable")) return TEXT("Paused: acquisition unavailable");
    if (Plan.NeedsOfferReview()) return TEXT("Paused: review changed eligibility");
    if (Plan.Status==TEXT("cancelled")) return TEXT("Cancelled");
    return TEXT("Saved plan");
}
bool HasSelectedDrawTarget(const FOGAcquisitionPlanRequest& Request)
{ return Request.TargetIdentityId.IsValid() || Request.TargetVersionId.IsValid() ||
    !Request.MinimumRarity.IsNone() || Request.bRequireFeatured; }
// A presentation window, not a limit on receipts, offers or draws.
constexpr int32 PlanPageSize=8;
FString OfferChance(double P)
{
    if (P<=0) return TEXT("0%");
    if (P<.00000001) return TEXT("< 0.000001%");
    if (P<1 && P>.99999999) return TEXT("> 99.999999%");
    return FString::Printf(TEXT("%.6f%%"),100.0*FMath::Min(P,1.0));
}
FString FormCaption(const FOGContentId& Id)
{
    return UOGNativeUiContentDefinition::LabelOr(TEXT("version"),Id,
        FText::FromString(TEXT("Form name unavailable"))).ToString();
}
}

void UOGAcquisitionPlanButton::Invoke() { if (Panel) Panel->Invoke(Action,Generation); }
void UOGAcquisitionPlanInput::Changed(const FText& Text) { if (Panel) Panel->Edit(Field,Text.ToString(),Generation); }
void UOGAcquisitionPlanSelector::Changed(FString Value,ESelectInfo::Type) { if (Panel) Panel->Select(Field,Value,Generation); }

void UOGNativeAcquisitionPlanWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized(); SetIsFocusable(true);
    auto* Safe=WidgetTree->ConstructWidget<USafeZone>(); WidgetTree->RootWidget=Safe;
    auto* Canvas=WidgetTree->ConstructWidget<UCanvasPanel>(); Safe->AddChild(Canvas);
    auto* Scrim=WidgetTree->ConstructWidget<UBorder>(); Scrim->SetBrushColor(FLinearColor(.008f,.009f,.018f,.96f));
    auto* Shield=WidgetTree->ConstructWidget<UButton>(); FOGNativeUiStyle::SkinButton(*Shield);
    Shield->AddChild(Scrim);
    auto* S=Canvas->AddChildToCanvas(Shield); S->SetAnchors(FAnchors(0,0,1,1)); S->SetOffsets(FMargin(0));
    PageScroll=WidgetTree->ConstructWidget<UScrollBox>();
    Body=WidgetTree->ConstructWidget<UVerticalBox>(); PageScroll->AddChild(Body);
    auto* Pad=WidgetTree->ConstructWidget<UBorder>(); Pad->SetBrushColor(FLinearColor::Transparent);
    Pad->SetPadding(FMargin(20)); Pad->AddChild(PageScroll);
    auto* Frame=FOGNativeUiStyle::Surface(*WidgetTree,Pad,EOGNativeSurface::Panel);
    S=Canvas->AddChildToCanvas(Frame); S->SetAnchors(FAnchors(.04f,.035f,.96f,.965f)); S->SetOffsets(FMargin(0));
}
void UOGNativeAcquisitionPlanWidget::NativeConstruct()
{
    Super::NativeConstruct();
    Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::Release);
    BackgroundHandle=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(this,&ThisClass::Background);
    ForegroundHandle=FCoreDelegates::ApplicationHasEnteredForegroundDelegate.AddUObject(this,&ThisClass::Foreground);
}
void UOGNativeAcquisitionPlanWidget::NativeDestruct()
{
    FOGAcquisitionCameraGroup::Release(ResultCameras);
    bRunning=false; ++ViewSerial;
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(BackgroundHandle); BackgroundHandle.Reset();
    FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Remove(ForegroundHandle); ForegroundHandle.Reset();
    Super::NativeDestruct();
}
void UOGNativeAcquisitionPlanWidget::Open(const FOGEntityId& Ruler,const FOGGachaBannerDefinition& Source)
{
    Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    Owner=Ruler; Banner=Source; bSourceChanged=false; BoundStore=Core.IsValid()?Core->GetWorldStore():nullptr;
    bArchiveOnly=!Source.BannerId.IsValid(); bRunning=bBusy=bRefresh=bSubmitted=bSuspended=false;
    Feedback.Reset(); Review={}; Active={}; HistoryPage={}; OfferStart=SavedStart=0; RecentResults.Reset(); Saved.Reset();
    FOGCanonicalReadStamp Stamp;
    if (!BoundStore || !BoundStore->TryGetCanonicalReadStamp(Stamp)) { Release(); return; }
    BoundDatabaseEpoch=Stamp.DatabaseEpoch;
    Draft={}; Draft.RulerId=Owner; Draft.BannerId=Banner.BannerId;
    FOGPlayerProfileSettings Profile; FString ProfileError;
    bReducedMotion=FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,ProfileError)
        && Profile.bReducedMotion;
    bRevealEach=true; bReviewCancel=false; bManualDraw=false; NextAdvance=0;
    Inputs.Reset(); Inputs.Add(TEXT("quantity"),TEXT("10")); Inputs.Add(TEXT("matches"),TEXT("1"));
    Inputs.Add(TEXT("budget:")+Banner.CurrencyId.ToString(),TEXT("0"));
    for (const auto& Id:Banner.CompatibleTicketIds) Inputs.Add(TEXT("budget:")+Id.ToString(),TEXT("0"));
    if (auto* Library=UOGDefinitionLibrary::Get()) LibraryRevision=Library->GetRevision();
    ReadSaved(); Rebuild(); SetKeyboardFocus();
}
bool UOGNativeAcquisitionPlanWidget::Resolve(FString& Error) const
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    FOGCanonicalReadStamp Stamp;
    if (!Core.IsValid() || !Core->IsCoreReady() || Core->GetWorldStore()!=BoundStore || !BoundStore ||
        !BoundStore->TryGetCanonicalReadStamp(Stamp) || Stamp.DatabaseEpoch!=BoundDatabaseEpoch ||
        !Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=Owner ||
        Session->CurrentDestination!=EOGRulerPrimaryDestination::Gacha)
    { Error=TEXT("Return to acquisition in your current World to continue this saved plan."); return false; }
    return true;
}
void UOGNativeAcquisitionPlanWidget::Release()
{
    FOGAcquisitionCameraGroup::Release(ResultCameras);
    bRunning=false; ++ViewSerial; BoundStore=nullptr; BoundDatabaseEpoch=0; Owner={};
    Review={}; Active={}; HistoryPage={}; Saved.Reset(); RecentResults.Reset(); bSubmitted=false; RemoveFromParent();
}
void UOGNativeAcquisitionPlanWidget::Close()
{
    FOGAcquisitionCameraGroup::Release(ResultCameras);
    bRunning=false; bManualDraw=false; ++ViewSerial; RemoveFromParent();
}
void UOGNativeAcquisitionPlanWidget::Background()
{
    FOGAcquisitionCameraGroup::Release(ResultCameras);
    bSuspended=true; bRunning=false; bManualDraw=false; bReviewCancel=false; ++ViewSerial;
    if (!bArchiveOnly) { ClearReview(); Feedback=TEXT("Drawing paused. Review the saved plan before continuing."); }
    bRefresh=true;
}
void UOGNativeAcquisitionPlanWidget::Foreground()
{ bSuspended=false; bRefresh=true; }
void UOGNativeAcquisitionPlanWidget::ClearReview()
{ if (!bSubmitted) { Review={}; Draft.RequestId={}; Draft.Seed=0; } }
void UOGNativeAcquisitionPlanWidget::NativeTick(const FGeometry& Geometry,float Delta)
{
    Super::NativeTick(Geometry,Delta); if (bSuspended) return;
    FString Error;
    if (!Resolve(Error)) { Release(); return; }
    if (auto* Library=UOGDefinitionLibrary::Get(); !bArchiveOnly && Library && LibraryRevision!=Library->GetRevision())
    {
        LibraryRevision=Library->GetRevision(); bRunning=false; bSourceChanged=true; ClearReview();
        Feedback=TEXT("Available content changed. Reopen this banner before creating a new plan; existing plans retain their original terms.");
        bRefresh=true;
    }
    if (bRefresh && !bBusy) { bRefresh=false; Rebuild(); }
    if (!bArchiveOnly && !HistoryPage.Plan.IsValid() && !Review.ReviewedTransition.IsValid() &&
        bRunning && !bBusy && IsInViewport() && GetVisibility()==ESlateVisibility::Visible &&
        FPlatformTime::Seconds()>=NextAdvance) Advance();
}
FReply UOGNativeAcquisitionPlanWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key)
{
    if (Key.GetKey()==EKeys::Escape || Key.GetKey()==EKeys::Android_Back || Key.GetKey()==EKeys::Gamepad_FaceButton_Right)
    { if (!Key.IsRepeat()) NavigateBack(); return FReply::Handled(); }
    return Super::NativeOnKeyDown(Geometry,Key);
}
void UOGNativeAcquisitionPlanWidget::ReadSaved()
{
    FString Error; TArray<FOGAcquisitionPlanView> Read;
    if (!Resolve(Error) || !Core->ReadAcquisitionPlans(Read,Error))
    { Feedback=FOGNativeUiStyle::ActionFailure(TEXT("acquisition"),Error).ToString(); return; }
    Saved.Reset(); for (const auto& Plan:Read) if (bArchiveOnly || Plan.Request.BannerId==Banner.BannerId) Saved.Add(Plan);
    Saved.Sort([](const auto& A,const auto& B)
    { return A.UpdatedWorldTick!=B.UpdatedWorldTick?A.UpdatedWorldTick>B.UpdatedWorldTick:
        A.Request.RequestId.ToString()<B.Request.RequestId.ToString(); });
    if (!Saved.IsValidIndex(SavedStart)) SavedStart=0;
    const FOGEntityId Wanted=Active.Request.RequestId.IsValid()?Active.Request.RequestId:Draft.RequestId;
    if (const auto* Found=Saved.FindByPredicate([&](const auto& Plan){return Plan.Request.RequestId==Wanted;}))
    {
        if (Active.LastResultReceipt!=Found->LastResultReceipt) RecentResults.Reset();
        Active=*Found; bSubmitted=false; Review={};
    }
}
FString UOGNativeAcquisitionPlanWidget::IdentityName(const FOGContentId& Id) const
{
    if (!Id.IsValid()) return TEXT("Any Identity");
    FOGNativeUiLabel Label;
    if (UOGNativeUiContentDefinition::FindLabel(TEXT("identity"),Id,Label)) return Label.Label.ToString();
    if (UOGNativeUiContentDefinition::FindLabel(TEXT("character"),Id,Label)) return Label.Label.ToString();
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const auto* Identity=Session?Session->OwnedRoster.FindByPredicate([&](const auto& Row){return Row.IdentityId==Id;}):nullptr;
    return Identity && !Identity->DisplayNameKey.IsEmpty()?Identity->DisplayNameKey:TEXT("Name unavailable");
}
FString UOGNativeAcquisitionPlanWidget::ResourceName(const FOGContentId& Id) const
{
    const int32 Priority=Banner.CompatibleTicketIds.IndexOfByKey(Id);
    FString Fallback=TEXT("Draw resource");
    if (Id==Banner.CurrencyId) Fallback=TEXT("Banner currency");
    else if (Priority!=INDEX_NONE) Fallback=FString::Printf(TEXT("Single-draw ticket · priority %d"),Priority+1);
    else if (bArchiveOnly)
    {
        const int32 Index=Active.Request.Budgets.IndexOfByPredicate([&](const auto& Row){return Row.ResourceId==Id;});
        if (Index!=INDEX_NONE) Fallback=FString::Printf(TEXT("Draw resource %d"),Index+1);
    }
    return UOGNativeUiContentDefinition::LabelOr(TEXT("resource"),Id,FText::FromString(Fallback)).ToString();
}
void UOGNativeAcquisitionPlanWidget::Text(const FString& Value,ETextJustify::Type Align,bool Heading)
{
    if (!Body || Value.IsEmpty()) return;
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Value));
    FOGNativeUiStyle::StyleText(*Label,Heading?EOGNativeTextRole::Heading:EOGNativeTextRole::Body);
    Label->SetAutoWrapText(true);
    Label->SetJustification(Align); Body->AddChildToVerticalBox(Label)->SetPadding(FMargin(0,7));
}
void UOGNativeAcquisitionPlanWidget::Button(const FString& Caption,const FString& Action,bool Enabled)
{
    auto* B=WidgetTree->ConstructWidget<UOGAcquisitionPlanButton>(); B->Panel=this; B->Action=Action; B->Generation=ViewSerial;
    FOGNativeUiStyle::SkinButton(*B); B->SetIsEnabled(Enabled && !bBusy);
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Caption));
    FOGNativeUiStyle::StyleText(*Label,EOGNativeTextRole::Body,true); Label->SetJustification(ETextJustify::Center);
    Label->SetAutoWrapText(true);
    auto* Size=WidgetTree->ConstructWidget<USizeBox>(); Size->SetMinDesiredHeight(48); Size->AddChild(Label); B->AddChild(Size);
    B->OnClicked.AddDynamic(B,&UOGAcquisitionPlanButton::Invoke);
    Body->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,B,EOGNativeSurface::Action))->SetPadding(FMargin(0,4));
}
void UOGNativeAcquisitionPlanWidget::Input(const FString& Label,const FString& Field)
{
    Text(Label); auto* Edit=WidgetTree->ConstructWidget<UOGAcquisitionPlanInput>();
    FOGNativeUiStyle::StyleSearch(*Edit); Edit->SetText(FText::FromString(Inputs.FindRef(Field)));
    Edit->Panel=this; Edit->Field=Field; Edit->Generation=ViewSerial;
    Edit->OnTextChanged.AddDynamic(Edit,&UOGAcquisitionPlanInput::Changed);
    auto* Size=WidgetTree->ConstructWidget<USizeBox>(); Size->SetMinDesiredHeight(48); Size->AddChild(Edit);
    Body->AddChildToVerticalBox(Size)->SetPadding(FMargin(0,4));
}
void UOGNativeAcquisitionPlanWidget::Selector(FName Field,const FString& Label,const TArray<FString>& Options,const FString& Selected)
{
    Text(Label); auto* Select=WidgetTree->ConstructWidget<UOGAcquisitionPlanSelector>();
    for (const auto& Option:Options) Select->AddOption(Option);
    Select->SetSelectedOption(Selected); Select->Panel=this; Select->Field=Field; Select->Generation=ViewSerial;
    Select->OnSelectionChanged.AddDynamic(Select,&UOGAcquisitionPlanSelector::Changed);
    auto* Size=WidgetTree->ConstructWidget<USizeBox>(); Size->SetMinDesiredHeight(48); Size->AddChild(Select);
    Body->AddChildToVerticalBox(Size)->SetPadding(FMargin(0,4));
}

void UOGNativeAcquisitionPlanWidget::ReadResults(int64 ThroughOrdinal,bool bLatestOnly)
{
    if (bRunning || bBusy || !Active.Request.RequestId.IsValid() || Active.CompletedPulls<=0) return;
    FString Error; FOGAcquisitionResultPage Page;
    if (!Resolve(Error) || !Core->ReadAcquisitionResults(Active.Request.RequestId,ThroughOrdinal,
        bLatestOnly?1:PlanPageSize,Page,Error) || Page.Plan!=Active.Request.RequestId ||
        Page.CompletedAtRead!=Active.CompletedPulls || Page.Results.IsEmpty())
    {
        HistoryPage={}; RecentResults.Reset(); ReadSaved();
        Feedback=TEXT("Saved progress changed or a receipt is unavailable. Reopen the plan before reviewing its results.");
        return;
    }
    Feedback.Reset();
    if (bLatestOnly) RecentResults=MoveTemp(Page.Results);
    else HistoryPage=MoveTemp(Page);
}
void UOGNativeAcquisitionPlanWidget::ShowResults()
{
    const auto Page=HistoryPage;
    Text(FString::Printf(TEXT("Saved draws %lld to %lld of %lld"),Page.NewestOrdinal-(Page.Results.Num()-1),
        Page.NewestOrdinal,Page.CompletedAtRead),ETextJustify::Left,true);
    Text(TEXT("Newest first. These are the copies and payments recorded at the time, not their current forms or balances."));
    Button(TEXT("BACK TO PLAN"),TEXT("back-from-history"));
    if (Page.NewestOrdinal<Page.CompletedAtRead) Button(TEXT("NEWER DRAWS"),TEXT("newer-results"));
    int64 Ordinal=Page.NewestOrdinal;
    for (const auto& Result:Page.Results)
    {
        Text(FString::Printf(TEXT("Draw %lld   ·   %s"),Ordinal--,*ResultCaption(Result)),ETextJustify::Left,true);
        if (Page.HeroicCopies.Contains(Result.ManifestationId))
            Text(TEXT("A new Manifestation from a Heroic Record. This did not restore the original individual."));
        const auto& State=Result.UpdatedState;
        Text(FString::Printf(TEXT("Paid %lld %s (%s). %s"),Result.PaymentAmount,*ResourceName(Result.PaymentResourceId),
            Result.bUsedTicket?TEXT("ticket"):TEXT("currency"),
            Result.bTopRarity?TEXT("Top rarity reached."):TEXT("")));
        if (Result.bAdvancedBannerPity)
            Text(FString::Printf(TEXT("Shared draw %lld · %d since top rarity%s"),State.TotalPulls,State.PullsSinceTopRarity,
                State.bFeaturedGuarantee?TEXT(" · featured guarantee held"):TEXT("")));
        else Text(TEXT("This draw did not advance shared pity."));
        UOGNativeAcquisitionModelWidget::Offer(*WidgetTree,*Body,Core.Get(),Owner,Result,ResultCameras);
    }
    if (Page.NextOlderOrdinal>0) Button(TEXT("OLDER DRAWS"),TEXT("older-results"));
}
void UOGNativeAcquisitionPlanWidget::ShowOffer()
{
    const auto& R=Review.Request;
    const bool Renewal=Review.ReviewedTransition.IsValid();
    Text(Renewal?TEXT("REVIEW THE CHANGED OFFER"):TEXT("REVIEW PLAN"),ETextJustify::Left,true);
    if (Renewal)
        Text(FString::Printf(TEXT("Paused after %lld saved draws. Only the unused budget and remaining target are shown. Continuing keeps your existing results, shared pity and ten-draw group."),Review.CompletedAtReview));
    Text(FString::Printf(TEXT("At most %lld more draws. Current balances and these limits can fund up to %lld."),
        R.MaximumPulls,Review.AffordablePulls));
    for (const auto& Budget:R.Budgets)
    {
        const auto* Available=Review.Available.FindByPredicate([&](const auto& Row){return Row.ResourceId==Budget.ResourceId;});
        Text(ResourceName(Budget.ResourceId)+FString::Printf(TEXT(" · spend no more than %lld · "),Budget.MaximumSpend)+
            (Available?LexToString(Available->MaximumSpend)+TEXT(" held"):FString(TEXT("balance unavailable"))));
    }
    if (Review.NextPaymentResource.IsValid())
        Text(TEXT("Next draw: ")+LexToString(Review.NextPaymentAmount)+TEXT(" ")+ResourceName(Review.NextPaymentResource));
    if (HasSelectedDrawTarget(R))
    {
        FString Target=TEXT("Stop after ")+LexToString(R.MatchingResults)+TEXT(" more matching results");
        if (R.TargetIdentityId.IsValid()) Target+=TEXT(" · ")+IdentityName(R.TargetIdentityId);
        if (R.TargetVersionId.IsValid()) Target+=TEXT(" · ")+FormCaption(R.TargetVersionId);
        if (!R.MinimumRarity.IsNone()) Target+=TEXT(" · ")+R.MinimumRarity.ToString()+TEXT(" or higher");
        if (R.bRequireFeatured) Target+=TEXT(" · featured");
        Text(Target+TEXT(". All selected conditions must match the same result."));
        if (!Review.NextDrawRates.IsEmpty()) Text(TEXT("Chance of a match on the next draw: ")+OfferChance(Review.NextTargetProbability));
    }
    Text(TEXT("Single-draw tickets follow this banner's priority within your limits. Multi-draw, guaranteed and selector tickets use separate controls."));
    for (const auto& Missing:Review.MissingRequirements) Text(Missing);
    const int32 Count=Review.NextDrawRates.Num();
    if (Count>0)
    {
        Text(FString::Printf(TEXT("%d draws since %s%s"),Review.Pity.PullsSinceTopRarity,*Review.TopRarity.ToString(),
            Review.Pity.bFeaturedGuarantee?TEXT(" · featured guarantee held"):TEXT("")));
        if (Review.bNextDrawUsesFloor)
            Text(TEXT("The next draw completes this group of ten. Shown chances include the ")+Review.FloorRarity.ToString()+TEXT(" minimum."));
        else Text(TEXT("Minimum in each completed group of ten: ")+Review.FloorRarity.ToString()+TEXT("."));
        Text(TEXT("Next draw only. Chances are rounded and change with shared pity. Choosing a target does not increase its chance."));
        if (!Review.NextDrawRates.IsValidIndex(OfferStart)) OfferStart=0;
        const int32 End=OfferStart+FMath::Min(PlanPageSize,Count-OfferStart);
        Text(FString::Printf(TEXT("Current options %d to %d of %d"),OfferStart+1,End,Count),ETextJustify::Left,true);
        if (OfferStart>0) Button(TEXT("PREVIOUS OPTIONS"),TEXT("newer-offer"));
        for (int32 I=OfferStart;I<End;++I)
        {
            const auto& Rate=Review.NextDrawRates[I]; const auto& E=Rate.Entry;
            Text(LexToString(I+1)+TEXT(". ")+IdentityName(E.IdentityId)+TEXT(" · ")+FormCaption(E.VersionId)+TEXT(" · ")+E.Rarity.ToString()+
                (E.bFeatured?TEXT(" · Featured"):TEXT(""))+(E.HeroicPatternId.IsValid()?TEXT(" · Heroic Pattern"):TEXT(""))+
                TEXT("   ")+OfferChance(Rate.Probability));
        }
        if (End<Count) Button(TEXT("MORE OPTIONS"),TEXT("older-offer"));
    }
    const bool CanConfirm=!bArchiveOnly && !bSourceChanged && Review.bCanStart && Count>0 &&
        !Review.ConfirmationToken.IsEmpty() && (!Renewal || (Active.NeedsOfferReview() &&
        Active.LastTransitionReceipt==Review.ReviewedTransition && Active.Request.RequestId==R.RequestId &&
        Active.CompletedPulls==Review.CompletedAtReview));
    Button(Renewal?TEXT("ACCEPT UPDATED OFFER AND CONTINUE"):TEXT("CONFIRM AND BEGIN"),
        Renewal?TEXT("confirm-pool"):TEXT("confirm"),CanConfirm);
    Button(Renewal?TEXT("KEEP PAUSED"):TEXT("EDIT LIMITS"),Renewal?TEXT("keep-pool"):TEXT("edit"));
}
void UOGNativeAcquisitionPlanWidget::ReviewChangedPool()
{
    if (bArchiveOnly || bRunning || bReviewCancel || bSourceChanged || !Active.NeedsOfferReview()) return;
    FOGAcquisitionPlanPreview Prepared; FString Error;
    if (!Resolve(Error) || !Core->PreviewAcquisitionContinuation(Active.Request.RequestId,Prepared,Error) ||
        Prepared.ReviewedTransition!=Active.LastTransitionReceipt || !Prepared.ReviewedTransition.IsValid() ||
        Prepared.Request.RequestId!=Active.Request.RequestId || Prepared.Request.RulerId!=Owner ||
        Prepared.Request.BannerId!=Banner.BannerId || Prepared.CompletedAtReview!=Active.CompletedPulls)
    {
        ReadSaved(); Feedback=TEXT("The current offer cannot be confirmed. Existing results and spending limits are unchanged.");
        return;
    }
    Review=MoveTemp(Prepared); OfferStart=0; Feedback.Reset();
}
void UOGNativeAcquisitionPlanWidget::ConfirmChangedPool()
{
    if (bArchiveOnly || bRunning || bReviewCancel || bSourceChanged || bSubmitted || !Active.NeedsOfferReview() ||
        !Review.bCanStart || Review.NextDrawRates.IsEmpty() || Review.ConfirmationToken.IsEmpty() ||
        !Review.ReviewedTransition.IsValid() || Review.ReviewedTransition!=Active.LastTransitionReceipt ||
        Review.CompletedAtReview!=Active.CompletedPulls || Review.Request.RequestId!=Active.Request.RequestId) return;
    TGuardValue<bool> Guard(bBusy,true);
    const FOGEntityId Plan=Active.Request.RequestId;
    FString Error; FOGAcquisitionPlanView Continued;
    const FString Token=Review.ConfirmationToken;
    ClearReview(); bRunning=false; bManualDraw=false;
    if (!Resolve(Error) || !Core->ChangeAcquisitionPlanState(Plan,false,Continued,Error,Token) ||
        !Resolve(Error) || Active.Request.RequestId!=Plan || Continued.Request.RequestId!=Plan ||
        Continued.CompletedPulls!=Active.CompletedPulls)
    {
        ReadSaved(); Feedback=TEXT("The offer changed again or is unavailable. Drawing remains paused. Review the saved plan.");
        return;
    }
    Active=MoveTemp(Continued);
    bRunning=Active.CanAdvance() && !bSuspended && IsInViewport() && Owner.IsValid();
    Feedback=bRunning?TEXT("Updated offer accepted. Continuing within the remaining limits."):TEXT("Offer updated. Drawing paused.");
}
void UOGNativeAcquisitionPlanWidget::ReturnToList()
{
    bRunning=bManualDraw=bReviewCancel=false; Active={}; HistoryPage={}; RecentResults.Reset();
    Feedback.Reset(); ClearReview(); ReadSaved(); bResetScroll=true;
}
bool UOGNativeAcquisitionPlanWidget::HandleBack()
{
    if (bBusy) return true;
    if (ResultCameras && ResultCameras->CloseActive()) return true;
    if (bRunning)
    { bRunning=bManualDraw=false; Feedback=TEXT("Drawing paused. All completed draws are saved."); }
    else if (HistoryPage.Plan.IsValid()) HistoryPage={};
    else if (bReviewCancel) bReviewCancel=false;
    else if (Review.Request.RequestId.IsValid() && !bSubmitted) ClearReview();
    else if (Active.Request.RequestId.IsValid()) ReturnToList();
    else return false;
    bRefresh=true; bResetScroll=true; return true;
}
void UOGNativeAcquisitionPlanWidget::Rebuild()
{
    if (!Body) return;
    FOGAcquisitionCameraGroup::Release(ResultCameras);
    ++ViewSerial; Body->ClearChildren(); ProgressText=SpendingText=nullptr;
    Choices.Reset(); Rarities.Reset();
    if (bResetScroll) { if (PageScroll) PageScroll->ScrollToStart(); SetKeyboardFocus(); bResetScroll=false; }
    Text(bArchiveOnly?TEXT("DRAW ARCHIVE"):TEXT("ACQUISITION PLAN"),ETextJustify::Center,true);
    if (bArchiveOnly) Text(TEXT("Past results only. Browsing never draws or spends."));
    if (!Feedback.IsEmpty()) Text(Feedback);
    Button(TEXT("CLOSE"),TEXT("close"));
    if (HistoryPage.Plan.IsValid()) { ShowResults(); return; }
    if (Review.ReviewedTransition.IsValid()) { ShowOffer(); return; }
    if (Active.Request.RequestId.IsValid())
    {
        if (bRunning) Button(TEXT("PAUSE DRAWING"),TEXT("pause"));
        const auto Line=[&]()
        {
            auto* Label=WidgetTree->ConstructWidget<UTextBlock>();
            FOGNativeUiStyle::StyleText(*Label,EOGNativeTextRole::Body); Label->SetAutoWrapText(true);
            Body->AddChildToVerticalBox(Label)->SetPadding(FMargin(0,8)); return Label;
        };
        ProgressText=Line(); SpendingText=Line(); RefreshProgress();
        if (!RecentResults.IsEmpty())
        {
            const auto Latest=RecentResults[0];
            auto* Card=WidgetTree->ConstructWidget<UVerticalBox>();
            auto* Caption=WidgetTree->ConstructWidget<UTextBlock>();
            Caption->SetText(FText::FromString(ResultCaption(Latest)+TEXT("\nPaid ")+LexToString(Latest.PaymentAmount)+
                TEXT(" ")+ResourceName(Latest.PaymentResourceId)));
            FOGNativeUiStyle::StyleText(*Caption,EOGNativeTextRole::Heading);
            Caption->SetJustification(ETextJustify::Center); Caption->SetAutoWrapText(true);
            Card->AddChildToVerticalBox(Caption)->SetPadding(FMargin(12,18));
            if (!bRunning && !bReviewCancel)
                UOGNativeAcquisitionModelWidget::Offer(*WidgetTree,*Card,Core.Get(),Owner,Latest,ResultCameras);
            Body->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Card,EOGNativeSurface::Hero))->SetPadding(FMargin(0,12));
            if (!bArchiveOnly && !bRunning && !bReviewCancel && Latest.ManifestationId.IsValid())
                Button(TEXT("OPEN LATEST OWNED COPY"),TEXT("open-copy"));
        }
        const auto& R=Active.Request;
        if (HasSelectedDrawTarget(R))
        {
            FString Target=TEXT("Stop after ")+LexToString(R.MatchingResults)+TEXT(" matching new results");
            if (R.TargetIdentityId.IsValid()) Target+=TEXT(" · ")+IdentityName(R.TargetIdentityId);
            if (R.TargetVersionId.IsValid()) Target+=TEXT(" · ")+FormCaption(R.TargetVersionId);
            if (!R.MinimumRarity.IsNone()) Target+=TEXT(" · ")+R.MinimumRarity.ToString()+TEXT(" or higher");
            if (R.bRequireFeatured) Target+=TEXT(" · featured");
            Text(Target);
        }
        if (!bRunning && !bReviewCancel && Active.CompletedPulls>0)
            Button(TEXT("BROWSE SAVED RESULTS"),TEXT("history"));
        if (!bArchiveOnly && bReviewCancel)
        {
            Text(TEXT("Cancel the remaining draws? All committed acquisitions and payments remain in your World."));
            Button(TEXT("CONFIRM CANCELLATION"),TEXT("confirm-cancel"));
            Button(TEXT("KEEP SAVED PLAN"),TEXT("keep"));
        }
        else if (!bArchiveOnly && !bRunning)
        {
            const bool CanResume=Active.CanAdvance() || Active.Status==TEXT("unavailable");
            if (Active.NeedsOfferReview())
            {
                Text(TEXT("Eligible results or their source changed. No draw was made. Review the current options before continuing."));
                Button(TEXT("REVIEW CHANGED OFFER"),TEXT("review-pool"),!bSourceChanged);
            }
            else if (CanResume)
            {
                Button(TEXT("CONTINUE SAVED PLAN"),TEXT("resume"),!bSourceChanged);
                Button(TEXT("DRAW ONE AND PAUSE"),TEXT("single"),!bSourceChanged);
            }
            if (CanResume || Active.NeedsOfferReview())
                Button(bRevealEach?TEXT("RESULT PACE: REVEAL EACH"):TEXT("RESULT PACE: QUICK"),TEXT("pace"));
            if (CanResume || Active.NeedsOfferReview() || Active.Status==TEXT("budget_reached"))
                Button(TEXT("CANCEL REMAINING DRAWS"),TEXT("cancel"));
        }
        Button(TEXT("RETURN TO PLANS"),TEXT("plans")); return;
    }
    if (bSubmitted)
    {
        Text(TEXT("This submitted plan keeps its original limits. Recover its saved state before starting another plan."));
        Button(TEXT("RECOVER SUBMITTED PLAN"),TEXT("confirm")); return;
    }
    if (Review.Request.RequestId.IsValid()) { ShowOffer(); return; }
    if (!Saved.IsEmpty())
    {
        Text(TEXT("SAVED PLANS"),ETextJustify::Left,true);
        if (SavedStart>0) Button(TEXT("NEWER PLANS"),TEXT("newer-plans"));
        const int32 End=SavedStart+FMath::Min(PlanPageSize,Saved.Num()-SavedStart);
        for (int32 I=SavedStart;I<End;++I)
        {
            const auto& Plan=Saved[I];
            const FString Title=UOGNativeUiContentDefinition::LabelOr(TEXT("gacha"),Plan.Request.BannerId,
                FText::FromString(TEXT("Saved plan"))).ToString();
            Button(FString::Printf(TEXT("%d. %s · %s · %lld / %lld draws · %lld matches"),
                I+1,*Title,*PlanStatus(Plan,false),Plan.CompletedPulls,Plan.Request.MaximumPulls,Plan.MatchedResults),
                TEXT("saved:")+LexToString(I));
        }
        if (End<Saved.Num()) Button(TEXT("OLDER PLANS"),TEXT("older-plans"));
    }
    else if (bArchiveOnly && Feedback.IsEmpty()) Text(TEXT("There are no saved draw plans in this World."));
    if (bArchiveOnly || bSourceChanged) return;
    Text(TEXT("Choose a quantity, exact spending limits and an optional stopping target. Each result is saved before the next draw. Closing this screen pauses drawing."));
    Text(TEXT("NEW PLAN"),ETextJustify::Left,true);
    Input(TEXT("Maximum number of draws"),TEXT("quantity"));
    TArray<FOGContentId> Resources=Banner.CompatibleTicketIds; Resources.AddUnique(Banner.CurrencyId);
    for (const auto& Resource:Resources)
    {
        int64 Balance=0; bool Found=false; FString Error;
        if (!BoundStore->TryReadResourceBalance(Owner,Resource,Found,Balance,Error,Core->GetCanonicalWorldTick()))
        { Text(TEXT("Current balance is unavailable. Reopen this screen before reviewing.")); continue; }
        Input(ResourceName(Resource)+FString::Printf(TEXT(" · %lld owned · maximum to spend"),Found?Balance:0),TEXT("budget:")+Resource.ToString());
    }
    Text(TEXT("Optional target"),ETextJustify::Left,true);
    Text(TEXT("Leave all target conditions empty to stop at the quantity or spending limit. Selected conditions must all match the same draw."));
    TArray<FString> IdentityOptions={TEXT("Any Identity")}; Choices.FindOrAdd(TEXT("identity")).Add(IdentityOptions[0],{});
    FString SelectedIdentity=IdentityOptions[0]; TSet<FOGContentId> Seen;
    for (const auto& Entry:Banner.Entries)
    {
        if (Entry.Weight<=0 || Seen.Contains(Entry.IdentityId)) continue;
        Seen.Add(Entry.IdentityId);
        const FString Caption=IdentityName(Entry.IdentityId)+FString::Printf(TEXT(" · option %d"),IdentityOptions.Num());
        IdentityOptions.Add(Caption); Choices.FindOrAdd(TEXT("identity")).Add(Caption,Entry.IdentityId);
        if (Entry.IdentityId==Draft.TargetIdentityId) SelectedIdentity=Caption;
    }
    Selector(TEXT("identity"),TEXT("Identity"),IdentityOptions,SelectedIdentity);
    TArray<FString> VersionOptions={TEXT("Any form")}; Choices.FindOrAdd(TEXT("version")).Add(VersionOptions[0],{});
    FString SelectedVersion=VersionOptions[0]; Seen.Reset();
    for (const auto& Entry:Banner.Entries)
    {
        if (Entry.Weight<=0 || Seen.Contains(Entry.VersionId) || (Draft.TargetIdentityId.IsValid() && Entry.IdentityId!=Draft.TargetIdentityId)) continue;
        Seen.Add(Entry.VersionId);
        FString Name=UOGNativeUiContentDefinition::LabelOr(TEXT("version"),Entry.VersionId,FText::FromString(TEXT("Form name unavailable"))).ToString();
        const FString Caption=IdentityName(Entry.IdentityId)+TEXT(" · ")+Name+TEXT(" · ")+Entry.Rarity.ToString()+
            FString::Printf(TEXT(" · option %d"),VersionOptions.Num());
        VersionOptions.Add(Caption); Choices.FindOrAdd(TEXT("version")).Add(Caption,Entry.VersionId);
        if (Entry.VersionId==Draft.TargetVersionId) SelectedVersion=Caption;
    }
    Selector(TEXT("version"),TEXT("Form"),VersionOptions,SelectedVersion);
    TArray<FString> RarityOptions={TEXT("Any rarity")}; Rarities.Add(RarityOptions[0],NAME_None);
    FString SelectedRarity=RarityOptions[0];
    for (const FName Rarity:{FName(TEXT("R")),FName(TEXT("SR")),FName(TEXT("SSR")),FName(TEXT("UR")),FName(TEXT("LR")),FName(TEXT("MR"))})
    {
        const FString Label=Rarity.ToString()+TEXT(" or higher"); RarityOptions.Add(Label); Rarities.Add(Label,Rarity);
        if (Draft.MinimumRarity==Rarity) SelectedRarity=Label;
    }
    Selector(TEXT("rarity"),TEXT("Minimum rarity"),RarityOptions,SelectedRarity);
    Button(Draft.bRequireFeatured?TEXT("FEATURED RESULT REQUIRED: YES"):TEXT("FEATURED RESULT REQUIRED: NO"),TEXT("featured"));
    Input(TEXT("Number of new matching results before stopping"),TEXT("matches"));
    Button(TEXT("REVIEW PLAN"),TEXT("review"));
}
FString UOGNativeAcquisitionPlanWidget::ResultCaption(const FOGGachaPullResult& Result) const
{
    FString Caption=IdentityName(Result.IdentityId)+TEXT(" · ")+Result.Rarity.ToString();
    if (Result.VersionId.IsValid())
        Caption+=TEXT("\n")+UOGNativeUiContentDefinition::LabelOr(TEXT("version"),Result.VersionId,
            FText::FromString(TEXT("Form name unavailable"))).ToString();
    Caption+=Result.bDuplicateIdentity?TEXT("\nIndependent copy"):TEXT("\nNew identity");
    if (Result.bFeatured) Caption+=TEXT(" · Featured");
    return Caption;
}
void UOGNativeAcquisitionPlanWidget::RefreshProgress()
{
    if (!Active.Request.RequestId.IsValid()) return;
    if (ProgressText) ProgressText->SetText(FText::FromString(FString::Printf(TEXT("%s\n%lld / %lld draws saved · %lld matching results"),
        *PlanStatus(Active,bRunning),Active.CompletedPulls,Active.Request.MaximumPulls,Active.MatchedResults)));
    FString Spent;
    for (const auto& Budget:Active.Request.Budgets)
    {
        const auto* Use=Active.Spent.FindByPredicate([&](const auto& Row){return Row.ResourceId==Budget.ResourceId;});
        Spent+=ResourceName(Budget.ResourceId)+FString::Printf(TEXT(": %lld / %lld spent\n"),Use?Use->MaximumSpend:0,Budget.MaximumSpend);
    }
    if (SpendingText) SpendingText->SetText(FText::FromString(Spent));
}
void UOGNativeAcquisitionPlanWidget::Edit(const FString& Field,const FString& Value,uint64 Generation)
{
    if (bBusy || bSuspended || bArchiveOnly || bSubmitted || Generation!=ViewSerial || !Inputs.Contains(Field)) return;
    Inputs[Field]=Value; ClearReview();
}
void UOGNativeAcquisitionPlanWidget::Select(FName Field,const FString& Value,uint64 Generation)
{
    if (bBusy || bSuspended || bArchiveOnly || bSubmitted || Generation!=ViewSerial) return;
    if (Field==TEXT("rarity"))
    { const auto* Rarity=Rarities.Find(Value); if (!Rarity) return; Draft.MinimumRarity=*Rarity; }
    else
    {
        const auto* Options=Choices.Find(Field); const auto* Choice=Options?Options->Find(Value):nullptr; if (!Choice) return;
        if (Field==TEXT("identity")) { Draft.TargetIdentityId=*Choice; Draft.TargetVersionId={}; }
        else if (Field==TEXT("version")) Draft.TargetVersionId=*Choice;
        else return;
    }
    ClearReview(); bRefresh=true;
}
void UOGNativeAcquisitionPlanWidget::ReviewDraft()
{
    FString Error; Feedback.Reset(); ClearReview(); OfferStart=0;
    if (!Resolve(Error)) { Feedback=Error; return; }
    if (bSourceChanged) { Feedback=TEXT("Reopen the current banner before reviewing a new plan."); return; }
    if (!ExactInteger(Inputs.FindRef(TEXT("quantity")),1,Draft.MaximumPulls) ||
        !ExactInteger(Inputs.FindRef(TEXT("matches")),1,Draft.MatchingResults))
    { Feedback=TEXT("Enter positive whole numbers for draw quantity and matching results."); return; }
    Draft.Budgets.Reset();
    TArray<FOGContentId> Resources=Banner.CompatibleTicketIds; Resources.AddUnique(Banner.CurrencyId);
    for (const auto& Resource:Resources)
    {
        FOGAcquisitionBudget Budget; Budget.ResourceId=Resource;
        if (!ExactInteger(Inputs.FindRef(TEXT("budget:")+Resource.ToString()),0,Budget.MaximumSpend))
        { Feedback=TEXT("Enter a whole number of zero or more for every spending limit."); return; }
        Draft.Budgets.Add(Budget);
    }
    Draft.RequestId=FOGEntityId::NewId(); const FGuid Seed=FGuid::NewGuid();
    Draft.Seed=static_cast<int64>((static_cast<uint64>(Seed.A)<<32)|Seed.B);
    if (!Core->PreviewAcquisitionPlan(Draft,Review,Error))
    { Feedback=FOGNativeUiStyle::ActionFailure(TEXT("acquisition"),Error).ToString(); ClearReview(); }
}
void UOGNativeAcquisitionPlanWidget::Invoke(const FString& Action,uint64 Generation)
{
    if (bBusy || bSuspended || Generation!=ViewSerial ||
        (bRefresh && Action!=TEXT("pause") && Action!=TEXT("close"))) return;
    if (Action==TEXT("close")) { Close(); return; }
    if (ResultCameras) ResultCameras->CloseActive();
    if (Generation!=ViewSerial || bBusy || bSuspended) return;
    FString Error; if (!Resolve(Error)) { Release(); return; }
    if (Action==TEXT("plans")) ReturnToList();
    else if (Action==TEXT("newer-plans") && SavedStart>0) SavedStart=FMath::Max(0,SavedStart-PlanPageSize);
    else if (Action==TEXT("older-plans") && Saved.Num()-SavedStart>PlanPageSize) SavedStart+=PlanPageSize;
    else if (Action.StartsWith(TEXT("saved:")))
    {
        int64 Index=0;
        if (!ExactInteger(Action.Mid(6),0,Index) || Index>MAX_int32 || !Saved.IsValidIndex(static_cast<int32>(Index))) return;
        Active=Saved[static_cast<int32>(Index)]; RecentResults.Reset(); HistoryPage={};
        bRunning=bManualDraw=bReviewCancel=false; Feedback.Reset(); ClearReview();
        if (Active.CompletedPulls>0) ReadResults(0,true);
    }
    else if (Action==TEXT("history") && !bRunning && !bReviewCancel) ReadResults(0);
    else if (Action==TEXT("back-from-history")) HistoryPage={};
    else if (Action==TEXT("older-results") && HistoryPage.NextOlderOrdinal>0)
        ReadResults(HistoryPage.NextOlderOrdinal);
    else if (Action==TEXT("newer-results") && HistoryPage.NewestOrdinal<HistoryPage.CompletedAtRead)
        ReadResults(HistoryPage.NewestOrdinal+FMath::Min<int64>(PlanPageSize,HistoryPage.CompletedAtRead-HistoryPage.NewestOrdinal));
    else if (bArchiveOnly || HistoryPage.Plan.IsValid()) return;
    else if (Action==TEXT("review-pool")) ReviewChangedPool();
    else if (Action==TEXT("confirm-pool")) ConfirmChangedPool();
    else if (Action==TEXT("keep-pool") && Review.ReviewedTransition.IsValid()) ClearReview();
    else if (Action==TEXT("newer-offer") && OfferStart>0) OfferStart=FMath::Max(0,OfferStart-PlanPageSize);
    else if (Action==TEXT("older-offer") && Review.NextDrawRates.Num()-OfferStart>PlanPageSize) OfferStart+=PlanPageSize;
    else if (Action==TEXT("review") && !Active.Request.RequestId.IsValid()) ReviewDraft();
    else if (Action==TEXT("edit") && !bSubmitted) ClearReview();
    else if (Action==TEXT("featured") && !bSubmitted) { Draft.bRequireFeatured=!Draft.bRequireFeatured; ClearReview(); }
    else if (Action==TEXT("confirm") && Review.Request.RequestId.IsValid() && Review.bCanStart &&
        !Review.ReviewedTransition.IsValid() && !Active.Request.RequestId.IsValid() && !bSourceChanged &&
        !Review.NextDrawRates.IsEmpty() && !Review.ConfirmationToken.IsEmpty())
    {
        TGuardValue<bool> Guard(bBusy,true); bSubmitted=true;
        const auto Request=Review.Request;
        const FString Token=Review.ConfirmationToken;
        FOGAcquisitionPlanView SavedPlan;
        if (Core->StartAcquisitionPlan(Request,Token,SavedPlan,Error) && Resolve(Error) &&
            SavedPlan.Request.RequestId==Request.RequestId)
        {
            bSubmitted=false; Review={}; Active=MoveTemp(SavedPlan);
            bRunning=Active.CanAdvance() && !bSuspended && IsInViewport() && Owner.IsValid();
            Feedback=bRunning?TEXT("Plan saved. Drawing begins within the confirmed limits."):TEXT("Plan saved. Drawing paused.");
        }
        else
        {
            Active={}; Feedback=TEXT("The plan could not be started. Review its current conditions before continuing.");
            FOGNativeUiStyle::ActionFailure(TEXT("acquisition"),Error); ReadSaved();
            if (!Active.Request.RequestId.IsValid()) { bSubmitted=false; Review={}; Draft.RequestId={}; }
        }
    }
    else if (Action==TEXT("pause")) { bRunning=false; bManualDraw=false; Feedback=TEXT("Drawing paused. All completed draws are saved."); }
    else if (Action==TEXT("pace") && !bReviewCancel) { bRevealEach=!bRevealEach; }
    else if ((Action==TEXT("resume") || Action==TEXT("single")) && Active.Request.RequestId.IsValid() &&
        !bRunning && !bReviewCancel && !bSourceChanged && !Active.NeedsOfferReview())
    {
        TGuardValue<bool> Guard(bBusy,true); FOGAcquisitionPlanView Continued;
        const FOGEntityId Plan=Active.Request.RequestId;
        if (Core->ChangeAcquisitionPlanState(Plan,false,Continued,Error) && Resolve(Error) &&
            Continued.Request.RequestId==Plan && Continued.CompletedPulls==Active.CompletedPulls)
        {
            Active=MoveTemp(Continued);
            bRunning=Active.CanAdvance() && !bSuspended && IsInViewport() && Owner.IsValid();
            bManualDraw=bRunning && Action==TEXT("single"); Feedback.Reset();
        }
        else { bRunning=false; bManualDraw=false; Feedback=FOGNativeUiStyle::ActionFailure(TEXT("acquisition"),Error).ToString(); ReadSaved(); }
    }
    else if (Action==TEXT("open-copy") && !bRunning && !bReviewCancel && !RecentResults.IsEmpty())
    {
        const FOGGachaPullResult Copy=RecentResults[0];
        auto* Session=GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
        if (Session && Session->SelectOwnedManifestation(Copy.IdentityId,Copy.ManifestationId,Error)
            && Session->Navigate(EOGRulerPrimaryDestination::Characters,Error)) { Close(); return; }
        Feedback=FOGNativeUiStyle::ActionFailure(TEXT("character selection"),Error).ToString();
    }
    else if (Action==TEXT("cancel") && Active.Request.RequestId.IsValid())
    { bRunning=false; bManualDraw=false; bReviewCancel=true; }
    else if (Action==TEXT("keep") && bReviewCancel) { bReviewCancel=false; }
    else if (Action==TEXT("confirm-cancel") && bReviewCancel && Active.Request.RequestId.IsValid())
    {
        bReviewCancel=false;
        TGuardValue<bool> Guard(bBusy,true); bRunning=false; FOGAcquisitionPlanView Cancelled;
        if (Core->ChangeAcquisitionPlanState(Active.Request.RequestId,true,Cancelled,Error))
        { Active=Cancelled; Feedback=TEXT("Remaining draws cancelled. Completed acquisitions are retained."); }
        else { Feedback=FOGNativeUiStyle::ActionFailure(TEXT("acquisition"),Error).ToString(); ReadSaved(); }
    }
    else return;
    bResetScroll=Action!=TEXT("featured") && Action!=TEXT("pace");
    bRefresh=true;
}
void UOGNativeAcquisitionPlanWidget::Advance()
{
    if (bArchiveOnly || bSuspended || HistoryPage.Plan.IsValid() || Review.Request.RequestId.IsValid() ||
        !Active.CanAdvance()) { bRunning=false; bRefresh=true; return; }
    FOGAcquisitionPlanView Next; TArray<FOGGachaPullResult> Results; FString Error;
    const FOGEntityId PlanId=Active.Request.RequestId; const int64 Expected=Active.CompletedPulls;
    bool Success=false;
    {
        TGuardValue<bool> Guard(bBusy,true);
        Success=Resolve(Error) && Core->AdvanceAcquisitionPlan(PlanId,Expected,Next,Results,Error);
    }
    if (!Owner.IsValid() || !BoundStore || Active.Request.RequestId!=PlanId) return;
    if (!Success)
    {
        bRunning=false; ReadSaved(); Feedback=TEXT("Drawing paused. Review the saved progress before continuing.");
        FOGNativeUiStyle::ActionFailure(TEXT("acquisition"),Error); bRefresh=true; return;
    }
    Active=MoveTemp(Next);
    // Historical pages are read from the canonical committed ordinals.
    // Keep only the result card shown here, not a second local history.
    if (!Results.IsEmpty()) { RecentResults.Reset(); RecentResults.Add(Results.Last()); }
    // The result is already committed. Choreography only controls when another
    // authorized draw may be requested; it never redraws or hides a debit.
    NextAdvance=FPlatformTime::Seconds()+(bRevealEach && !Results.IsEmpty()
        ?OGAcquisitionReveal::ResultInterval(Results.Last(),bReducedMotion):.10);
    if (!Active.CanAdvance()) { bRunning=false; Feedback=TEXT("Plan stopped: ")+PlanStatus(Active,false)+TEXT("."); }
    else if (bManualDraw) { bRunning=false; Feedback=TEXT("One draw saved. Continue when ready."); }
    bManualDraw=false;
    bRefresh=true;
}
