#include "UI/OGNativeBattleWidget.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGUiViewModelService.h"
#include "UI/OGNativeUiContent.h"
#include "UI/OGNativeTargetObservation.h"
#include "UI/OGNativeCombatHistoryWidget.h"
#include "Misc/ScopeExit.h"

#include "World/OGStartingRegionPresentation.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGWorldAbilityDefinition.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Combat/OGWorldPartyExecution.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGCombatIntentKnowledge.h"
#include "Persistence/OGWorldStore.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "UObject/UObjectIterator.h"
#include "Engine/World.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Components/Border.h"
#include "Components/ProgressBar.h"
#include "Components/ButtonSlot.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/Overlay.h"
#include "Components/SafeZone.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WrapBox.h"
#include "Components/WrapBoxSlot.h"
#include "Engine/GameInstance.h"
#include "GameFramework/PlayerController.h"
#include "Misc/Paths.h"

namespace
{
FSlateFontInfo BattleFont(int32 Size,bool Title=false)
{
    return FSlateFontInfo(Title?FPaths::ProjectContentDir()/TEXT("Slate/Fonts/Cinzel-Bold.ttf"):
        FPaths::EngineContentDir()/TEXT("Slate/Fonts/Roboto-Medium.ttf"),static_cast<float>(Size));
}
float HealthFraction(const FOGLargeNumber& Current,const FOGLargeNumber& Maximum)
{
    if (Current.GetSign()<=0||Maximum.GetSign()<=0) return 0.f;
    if (FOGLargeNumber::Compare(Current,Maximum)>=0) return 1.f;
    const int64 Difference=static_cast<int64>(Current.Exponent10)-Maximum.Exponent10;
    if (Difference < -38) return 0.f; // Below display precision, without overflowing combat-scale numbers.
    if (Difference > 38) return 1.f;
    const double Ratio=(static_cast<double>(Current.Significand)/Maximum.Significand)*FMath::Pow(10.0,static_cast<double>(Difference));
    return FMath::IsFinite(Ratio)?static_cast<float>(FMath::Clamp(Ratio,0.0,1.0)):0.f;
}
const FLinearColor Gold(.82f,.73f,.57f,1);
const FLinearColor Pale(.93f,.91f,.95f,1);
FString BattleSkillCopy(const FOGNativeBattleCommand& Command,const FString& Candidate)
{
    const FString Clean=Candidate.TrimStartAndEnd();
    if (Clean.IsEmpty() || FOGContentId(Clean).IsValid() ||
        Clean.Equals(Command.SkillId.ToString(),ESearchCase::IgnoreCase) ||
        Clean.Equals(Command.Id.ToString(),ESearchCase::IgnoreCase) || Clean.StartsWith(TEXT("diagnostic:")) ||
        Clean.StartsWith(TEXT("/Game/")) || Clean.StartsWith(TEXT("/Engine/")) ||
        Clean.StartsWith(TEXT("/Script/")) || Clean.StartsWith(TEXT("{"))) return {};
    return Clean;
}

FString BattleCommandFacts(const FOGTurnBattle& Battle,const FOGCombatUnitState& Source,
    const FOGNativeBattleCommand& Command,const FString& Hint)
{
    TArray<FString> Lines;
    if (!Hint.IsEmpty()) Lines.Add(Hint);
    const bool bWorld=Battle.GetState().ExecutionMode==EOGCombatExecutionMode::World;
    const auto* Native=Battle.ReadNativeAbilityDefinition(Source,Command.SkillId);
    if (Native)
    {
        switch (Native->Targets)
        {
        case EOGNativeAbilityTargets::Self: Lines.Add(TEXT("Self")); break;
        case EOGNativeAbilityTargets::SingleAlly:
            Lines.Add(Native->bIncludeSelf?TEXT("One ally or self"):TEXT("One other ally")); break;
        case EOGNativeAbilityTargets::AllAllies:
            Lines.Add(Native->bIncludeSelf?TEXT("All eligible allies, including self"):TEXT("All eligible allies except self")); break;
        case EOGNativeAbilityTargets::SingleEnemy: Lines.Add(TEXT("One opponent")); break;
        case EOGNativeAbilityTargets::AllEnemies: Lines.Add(TEXT("All eligible opponents")); break;
        default: break;
        }
        for (const auto& Cost:Native->ResourceCosts)
        {
            const auto* Meter=Source.BattleResources.FindByPredicate(
                [&](const auto& Row){return Row.ResourceId==Cost.ResourceId;});
            FString Name=Meter?BattleSkillCopy(Command,Meter->DisplayName.ToString()):FString();
            if (Name.IsEmpty() || Name.Equals(Cost.ResourceId.ToString(),ESearchCase::IgnoreCase))
                Name=TEXT("Resource");
            Lines.Add(FString::Printf(TEXT("%s cost · %lld"),*Name,static_cast<long long>(Cost.Amount)));
        }
        if (Native->SourceNonlethalHpCost.GetSign()>0)
            Lines.Add(TEXT("HP cost · ")+FOGUiNumberFormatter::Format(Native->SourceNonlethalHpCost,true,false)+
                TEXT(" · must survive payment"));
        if (!bWorld && Native->CooldownOwnerActions>0)
            Lines.Add(FString::Printf(TEXT("Cooldown · %d %s"),Native->CooldownOwnerActions,
                Native->CooldownOwnerActions==1?TEXT("own action"):TEXT("own actions")));
    }
    else if (Command.bSelfTarget) Lines.Add(TEXT("Self"));
    if (const auto* Timing=bWorld?Battle.FindWorldAbility(Source,Command.SkillId):nullptr)
    {
        const auto Seconds=[](int64 Milliseconds)
        {
            // Keep sub-second contact windows legible, without rounding a
            // small real delay to zero or claiming an earlier ready time.
            return FString::Printf(TEXT("%lld.%03lld s"),static_cast<long long>(Milliseconds/1000),
                static_cast<long long>(Milliseconds%1000));
        };
        Lines.Add(TEXT("Action · ")+Seconds(Timing->DurationMilliseconds));
        if (Timing->CooldownMilliseconds>0)
            Lines.Add(TEXT("Cooldown · ")+Seconds(Timing->CooldownMilliseconds));
        if (Native && !Native->bNoResourceCost)
        {
            if (Timing->CostTiming==EOGWorldAbilityCostTiming::AcceptedStart) Lines.Add(TEXT("Pay at start"));
            else if (Timing->CostTiming==EOGWorldAbilityCostTiming::FirstContact) Lines.Add(TEXT("Pay on first contact"));
            if (Timing->bRefundCostsOnCancel) Lines.Add(TEXT("Paid costs return on cancellation."));
        }
    }
    return FString::Join(Lines,TEXT("\n"));
}

// A short-lived projection of the engine's typed component collection. No
// independent actor registry and no retained reservation can authorize input.
struct FOGVisibleBattleBodies
{
    TMap<FOGEntityId,TWeakObjectPtr<UOGCanonicalCombatActorBindingComponent>> Claims;
    TSet<FOGEntityId> Ambiguous;
    TWeakObjectPtr<UWorld> World;
    FOGEntityId Battle;

    void Gather(UWorld* Current,const FOGEntityId& Id)
    {
        if (!Current || !IsInGameThread() || !Id.IsValid()) return;
        World=Current; Battle=Id;
        for (TObjectIterator<UOGCanonicalCombatActorBindingComponent> It;It;++It)
        {
            auto* Link=*It;
            if (!IsValid(Link) || Link->IsTemplate() || Link->GetWorld()!=Current ||
                Link->GetBoundBattleId()!=Id || !Link->GetBoundUnitId().IsValid()) continue;
            const auto Unit=Link->GetBoundUnitId();
            // A duplicate reservation is not resolved by iterator order, even
            // when one of the two is just now becoming visible.
            if (Claims.Contains(Unit)) Ambiguous.Add(Unit);
            else Claims.Add(Unit,Link);
        }
    }

    AActor* CurrentBody(const FOGEntityId& Id) const
    {
        const auto* Claim=Claims.Find(Id);
        auto* Link=Claim?Claim->Get():nullptr;
        auto* Actor=Link?Link->GetOwner():nullptr;
        if (!World.IsValid() || Ambiguous.Contains(Id) || !Link || !Link->IsRegistered() ||
            !IsValid(Actor) || Actor->IsActorBeingDestroyed() || Actor->IsHidden() ||
            Actor->GetWorld()!=World.Get() || !Link->IsBoundTo(Battle,Id) ||
            !Link->IsCurrentPhysicalBodyFor(Battle,Id)) return nullptr;
        return Actor;
    }
};
}
// Live rail controls are children of their original UMG panel. Keep only
// weak references here. A row may refresh its text or gauge in place, but
// never change the target, choice or ability under a player's held finger.
struct FOGNativeBattlePanel
{
    enum class EKind : uint8 { Action, Target, Readout };
    struct FRow
    {
        EKind Kind=EKind::Action;
        TWeakObjectPtr<UWidget> Root;
        TWeakObjectPtr<UOGNativeBattleButton> Control,Inspect;
        TWeakObjectPtr<UTextBlock> Title,Subtitle,Value;
        TWeakObjectPtr<UProgressBar> Meter;
        FString Hint;
        bool bSelected=false;
        bool bInspect=false;
        bool bMeter=false;
        bool bCritical=false;

        static void SetText(UTextBlock& Text,const FString& Copy)
        {
            if (!Text.GetText().ToString().Equals(Copy,ESearchCase::CaseSensitive))
                Text.SetText(FText::FromString(Copy));
        }
    };
    struct FList
    {
        TArray<FRow> Rows;
        int32 Cursor=0;
        bool bChanged=false;

        void Begin(UPanelWidget& Panel,bool bKeep)
        {
            Cursor=0;
            bChanged=!bKeep || Rows.Num()!=Panel.GetChildrenCount();
            if (bChanged) { Rows.Reset(); Panel.ClearChildren(); }
        }
        FRow* Match(UPanelWidget& Panel,EKind Kind)
        {
            if (!Rows.IsValidIndex(Cursor)) return nullptr;
            auto& Row=Rows[Cursor];
            return Row.Kind==Kind && Row.Root.IsValid() && Panel.GetChildAt(Cursor)==Row.Root.Get()?&Row:nullptr;
        }
        void Trim(UPanelWidget& Panel)
        {
            for (int32 I=Panel.GetChildrenCount()-1;I>=Cursor;--I)
            {
                Panel.RemoveChildAt(I); bChanged=true;
            }
            if (Rows.Num()>Cursor) Rows.SetNum(Cursor,EAllowShrinking::No);
        }
        FRow& Append(UPanelWidget& Panel,EKind Kind)
        {
            // A structural change replaces only the affected suffix.
            Trim(Panel);
            bChanged=true;
            ++Cursor;
            auto& Row=Rows.AddDefaulted_GetRef();
            Row.Kind=Kind;
            return Row;
        }
    };
    FList Cards,Actions,Party;
    FOGEntityId Battle,Subject;
    FOGContentId Version;
    int64 Revision=-1;
    FIntPoint Extent=FIntPoint::ZeroValue;
    bool bUpdating=false,bWorld=false,bDetails=false,bMirror=false;
    void Begin(UPanelWidget& Targets,UPanelWidget& Commands,UPanelWidget& Companions,const FOGEntityId& BattleId,
        const FOGCombatUnitState& Source,int64 KitRevision,FIntPoint Size,bool bRealTime,bool bReading,bool bLeft)
    {
        const bool bKeep=Battle==BattleId && Subject==Source.UnitEntityId && Version==Source.SkillSet.CurrentForm &&
            Revision==KitRevision && Size==Extent && bRealTime==bWorld && bReading==bDetails && bLeft==bMirror;
        Battle=BattleId; Subject=Source.UnitEntityId; Version=Source.SkillSet.CurrentForm;
        Extent=Size; Revision=KitRevision; bWorld=bRealTime; bDetails=bReading; bMirror=bLeft;
        Cards.Begin(Targets,bKeep); Actions.Begin(Commands,bKeep); Party.Begin(Companions,bKeep);
        bUpdating=true;
    }
    void Finish(UPanelWidget& Targets,UPanelWidget& Commands,UPanelWidget& Companions)
    {
        Cards.Trim(Targets); Actions.Trim(Commands); Party.Trim(Companions);
        bUpdating=false;
    }
};

void UOGNativeBattleButton::Invoke() { if (Screen && GetIsEnabled()) Screen->ActivatePresented(*this); }
bool UOGNativeBattleWidget::IsForCharacter(const AOGWorldPrototypeCharacter* InCharacter) const { return Character.Get()==InCharacter; }
void UOGNativeBattleWidget::BindCharacter(AOGWorldPrototypeCharacter* InCharacter)
{
    if (Character.Get()==InCharacter) return;
    LiveRail.Reset();
    CloseAbilityDetails(false);
    CloseTurnInspection();
    bShowingRulerCommands = false;
    RulerCommandFocus = RulerCommandBattle = FOGEntityId();
    Character=InCharacter; bEditingTactics=false; ResetTacticsEditor(); Signature.Reset(); LastActionMessage.Reset(); Refresh();
}
void UOGNativeBattleWidget::NativeConstruct()
{
    ON_SCOPE_EXIT { if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this); };

    Super::NativeConstruct();
    if (!WidgetTree || WidgetTree->RootWidget) return;
    SetIsFocusable(true);
    auto* Safe=WidgetTree->ConstructWidget<USafeZone>();
    Safe->SetVisibility(ESlateVisibility::SelfHitTestInvisible); WidgetTree->RootWidget=Safe;
    BattleCanvas=WidgetTree->ConstructWidget<UCanvasPanel>(); Safe->AddChild(BattleCanvas);
    BattleCanvas->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    auto Panel=[&](TObjectPtr<UCanvasPanelSlot>& Out,TObjectPtr<UWidget>* Shell=nullptr)
    {
        auto* Frame=WidgetTree->ConstructWidget<UBorder>();
        Frame->SetBrushColor(FLinearColor(.011f,.008f,.024f,.89f));
        Frame->SetPadding(FMargin(8.f,6.f));
        Frame->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
        auto* Layer=FOGNativeUiStyle::Surface(*WidgetTree,Frame);
        Layer->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
        if (Shell) *Shell=Layer;
        Out=BattleCanvas->AddChildToCanvas(Layer);
        Out->SetOffsets(FMargin(0));
        return Frame;
    };
    auto* Header=Panel(HeaderPanelSlot,&HeaderFrame);
    DetailScroll=WidgetTree->ConstructWidget<UScrollBox>();
    Header->AddChild(DetailScroll);
    auto* Column=WidgetTree->ConstructWidget<UVerticalBox>(); DetailScroll->AddChild(Column);
    Heading=WidgetTree->ConstructWidget<UTextBlock>(); Heading->SetFont(BattleFont(19,true));
    Heading->SetColorAndOpacity(Gold); Heading->SetAutoWrapText(true);
    Heading->SetWrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
    Column->AddChildToVerticalBox(Heading);
    auto AddMeter=[&](TObjectPtr<UProgressBar>& Meter,float Height)
    {
        Meter=WidgetTree->ConstructWidget<UProgressBar>();
        Meter->SetVisibility(ESlateVisibility::HitTestInvisible);
        auto* Bounds=WidgetTree->ConstructWidget<USizeBox>(); Bounds->SetHeightOverride(Height); Bounds->AddChild(Meter);
        Column->AddChildToVerticalBox(Bounds)->SetPadding(FMargin(0,3,0,0));
    };
    AddMeter(HealthBar,5); AddMeter(UltimateBar,3);
    Resources=WidgetTree->ConstructWidget<UTextBlock>(); Resources->SetFont(BattleFont(15));
    Resources->SetColorAndOpacity(Pale); Resources->SetAutoWrapText(true);
    Resources->SetWrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
    Column->AddChildToVerticalBox(Resources)->SetPadding(FMargin(0,4,0,0));

    // Independent scroll regions. A long ability name, standing effect, or
    // denial message must not displace target selection or the command list.
    auto* TargetPanel=Panel(TargetPanelSlot,&TargetFrame);
    TargetPanel->SetPadding(FMargin(6.f,4.f));
    Targets=WidgetTree->ConstructWidget<UScrollBox>();
    TargetPanel->AddChild(Targets);
    auto* PartyPanel=Panel(PartyPanelSlot,&PartyFrame);
    PartyFrame->SetVisibility(ESlateVisibility::Collapsed);
    PartyPanel->SetPadding(FMargin(4.f,2.f));
    PartyList=WidgetTree->ConstructWidget<UScrollBox>();
    PartyPanel->AddChild(PartyList);
    auto* Strip=Panel(TimelinePanelSlot,&TimelineFrame);
    Strip->SetPadding(FMargin(8.f,3.f));
    TimelineFrame->SetVisibility(ESlateVisibility::Collapsed);
    Timeline=WidgetTree->ConstructWidget<UScrollBox>();
    Timeline->SetOrientation(Orient_Horizontal);
    Strip->AddChild(Timeline);

    auto* Lower=Panel(ActionPanelSlot,&ActionFrame);
    auto* LowerColumn=WidgetTree->ConstructWidget<UVerticalBox>(); Lower->AddChild(LowerColumn);
    Feedback=WidgetTree->ConstructWidget<UTextBlock>(); Feedback->SetFont(BattleFont(15));
    Feedback->SetColorAndOpacity(Gold); Feedback->SetAutoWrapText(true);
    Feedback->SetWrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
    FeedbackScroll=WidgetTree->ConstructWidget<UScrollBox>(); FeedbackScroll->AddChild(Feedback);
    FeedbackBounds=WidgetTree->ConstructWidget<USizeBox>(); FeedbackBounds->AddChild(FeedbackScroll);
    LowerColumn->AddChildToVerticalBox(FeedbackBounds)->SetPadding(FMargin(0,0,0,6));
    ActionScroll=WidgetTree->ConstructWidget<UScrollBox>();
    LowerColumn->AddChildToVerticalBox(ActionScroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    Commands=WidgetTree->ConstructWidget<UWrapBox>(); Commands->SetExplicitWrapSize(true);
    Commands->SetInnerSlotPadding(FVector2D(8,8)); ActionScroll->AddChild(Commands);
    Refresh();
}
void UOGNativeBattleWidget::NativeDestruct()
{
    LiveRail.Reset();
    CloseAbilityDetails(false);
    CloseTurnInspection();
    bEditingTactics=false; ResetTacticsEditor();
    bShowingRulerCommands = false;
    RulerCommandFocus = RulerCommandBattle = FOGEntityId();
    Super::NativeDestruct();
}

TArray<FOGEntityId> UOGNativeBattleWidget::ReadSelection() const
{
    const auto* Game=GetGameInstance();
    const auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Character.IsValid() || !Battle) return {};
    return Character->ReadBattleCommandFocus(Battle->GetState().BattleId);
}

void UOGNativeBattleWidget::StampButton(UOGNativeBattleButton& Button)
{
    Button.PresentedSignature=Signature;
    Button.PresentedSource=RenderedSource;
    Button.PresentedSelection=ReadSelection();
    LiveButtons.Add(&Button);
    const auto* Game=GetGameInstance();
    const auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle) return;
    const auto& State=Battle->GetState();
    Button.PresentedBattle=State.BattleId;
    Button.PresentedKitRevision=Battle->GetNativeAbilityRevision();
    Button.PresentedVersion=RenderedVersion;
    Button.PresentedExecutionMode=static_cast<uint8>(State.ExecutionMode);
    Button.PresentedStatus=static_cast<uint8>(State.Status);
    if (State.ExecutionMode==EOGCombatExecutionMode::Turn)
        Button.PresentedTurnSequence=Battle->GetLog().GetNextSequence();
    if (Button.Command==TEXT("ruler_command_issue"))
    {
        if (State.RulerCommandSlots.IsValidIndex(Button.TargetIndex))
            Button.PresentedRulerCommand=State.RulerCommandSlots[Button.TargetIndex];
        Button.PresentedTarget=RulerCommandFocus;
    }
    else if (Button.Command.IsNone() || Button.Command==TEXT("ruler_command_target") ||
        Button.Command==TEXT("formation_unit") || Button.Command==TEXT("observe_target"))
    {
        if (Button.Command==TEXT("observe_target") && Character.IsValid())
        {
            Button.PresentedObservationRevision=Character->TargetObservationRevisionForHud();
            Button.PresentedTurnSequence=Battle->GetLog().GetNextSequence();
        }
        if (State.Units.IsValidIndex(Button.TargetIndex))
            Button.PresentedTarget=State.Units[Button.TargetIndex].UnitEntityId;
    }
}

UOGNativeBattleButton* UOGNativeBattleWidget::AddButton(UPanelWidget* Parent,const FString& Label,const FString& Hint,
    FName Command,int32 TargetIndex,bool Enabled,bool Selected,float Width,const FOGNativeBattleCommand* Ability)
{
    FOGNativeBattlePanel::FRow* Row=nullptr;
    if (LiveRail && LiveRail->bUpdating && Parent==Commands.Get())
    {
        auto& Items=LiveRail->Actions;
        auto* Existing=Items.Match(*Parent,FOGNativeBattlePanel::EKind::Action);
        auto* Prior=Existing?Existing->Control.Get():nullptr;
        if (Prior && !Prior->IsPressed() && Prior->Command==Command && Prior->TargetIndex==TargetIndex &&
            Prior->GetIsEnabled()==Enabled && Existing->bSelected==Selected && Existing->Title.IsValid() &&
            (Ability?(Prior->PresentedSkill==Ability->SkillId && Prior->PresentedBranch==Ability->Branch &&
                Prior->PresentedMode==Ability->Mode && Prior->PresentedSelection==ReadSelection()):!Prior->PresentedSkill.IsValid()))
        {
            ++Items.Cursor;
            StampButton(*Prior);
            Existing->SetText(*Existing->Title.Get(),Label);
            if (!Existing->Hint.Equals(Hint,ESearchCase::CaseSensitive))
            {
                Existing->Hint=Hint;
                Prior->SetToolTipText(FText::FromString(Hint));
            }
            return Prior;
        }
        Row=&Items.Append(*Parent,FOGNativeBattlePanel::EKind::Action);
    }
    auto* Bounds=WidgetTree->ConstructWidget<USizeBox>();
    Bounds->SetWidthOverride(Width); Bounds->SetMinDesiredHeight(56);
    Parent->AddChild(Bounds);
    auto* Button=WidgetTree->ConstructWidget<UOGNativeBattleButton>();
    Button->Screen=this; Button->Command=Command; Button->TargetIndex=TargetIndex;
    StampButton(*Button);
    // Native touch, keyboard and gamepad share the same authoritative action.
    Button->SetIsEnabled(Enabled); Button->SetToolTipText(FText::FromString(Hint));
    Button->SetTouchMethod(EButtonTouchMethod::PreciseTap);
    Button->SetBackgroundColor(Selected?FLinearColor(.26f,.17f,.31f,1):FLinearColor(.07f,.045f,.105f,1));
    Button->OnClicked.AddDynamic(Button,&UOGNativeBattleButton::Invoke);
    FOGNativeUiStyle::SkinButton(*Button);
    Bounds->AddChild(FOGNativeUiStyle::Surface(*WidgetTree,Button,Selected?EOGNativeSurface::PrimaryAction:EOGNativeSurface::Action,Selected));
    auto* Text=WidgetTree->ConstructWidget<UTextBlock>(); Text->SetFont(BattleFont(17));
    Text->SetAutoWrapText(true); Text->SetWrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
    Text->SetText(FText::FromString(Label));
    Text->SetColorAndOpacity(Selected?Gold:Enabled?Pale:FLinearColor(.49f,.47f,.53f,1));
    if (auto* NativeButtonSlot=Cast<UButtonSlot>(Button->AddChild(Text)))
    { NativeButtonSlot->SetPadding(FMargin(12,10)); NativeButtonSlot->SetVerticalAlignment(VAlign_Center); }
    if (Row)
    {
        Row->Root=Bounds; Row->Control=Button; Row->Title=Text;
        Row->Hint=Hint; Row->bSelected=Selected;
    }
    return Button;
}
FString UOGNativeBattleWidget::CombatFailure(const FString& Diagnostic) const
{
    return FOGNativeUiStyle::ActionFailure(TEXT("combat"),Diagnostic).ToString();
}
FString UOGNativeBattleWidget::OwnedCombatantName(const FOGCombatUnitState& Unit,const UOGGate12RulerSessionSubsystem& Session) const
{
    if (Unit.UnitEntityId==Session.BoundRulerId) return TEXT("Ruler");
    for (const auto& Identity:Session.OwnedRoster)
    {
        if (Identity.IdentityId!=Unit.IdentityId) continue;
        const int32 Copy=Identity.Manifestations.IndexOfByPredicate([&](const auto& M){return M.ManifestationId==Unit.UnitEntityId;});
        if (Copy==INDEX_NONE) continue;
        FString Name=UOGNativeUiContentDefinition::LabelOr(TEXT("identity"),Identity.IdentityId,FText::FromString(
            Identity.DisplayNameKey.IsEmpty() || Identity.DisplayNameKey==Identity.IdentityId.ToString()?TEXT("Manifestation"):Identity.DisplayNameKey)).ToString();
        const auto& Build=Identity.Manifestations[Copy].BuildLabel;
        if (!Build.IsEmpty()) Name+=TEXT(" · ")+Build;
        else if (Identity.Manifestations.Num()>1) Name+=FString::Printf(TEXT(" · %d"),Copy+1);
        return Name;
    }
    return TEXT("Ally");
}
FString UOGNativeBattleWidget::OwnedEffects(const FOGTurnBattle& Battle,const FOGCombatUnitState& Unit) const
{
    const auto& State=Battle.GetState();
    TArray<FString> Labels;
    for (const auto& Effect:Unit.NativeEffects)
    {
        const auto* Definition=Battle.FindNativeEffectDefinition(Effect.EffectId);
        if (!Definition) { Labels.Add(TEXT("Effect details unavailable")); continue; }
        FString Label=Definition->DisplayName.IsEmpty()?UOGNativeUiContentDefinition::LabelOr(
            TEXT("effect"),Effect.EffectId,FText::FromString(TEXT("Active effect"))).ToString():Definition->DisplayName.ToString();
        Label+=FString::Printf(TEXT(" ×%d"),Effect.Stacks);
        if (State.ExecutionMode==EOGCombatExecutionMode::World && Effect.ExpiresAtWorldMilliseconds>=0)
            Label+=FString::Printf(TEXT(" · %.1f s"),FMath::Max<int64>(0,Effect.ExpiresAtWorldMilliseconds-State.WorldElapsedMilliseconds)/1000.0);
        else if ((State.ExecutionMode==EOGCombatExecutionMode::Turn && Effect.RemainingActions>=0) ||
            (State.ExecutionMode==EOGCombatExecutionMode::World && Effect.ExpiresAtWorldMilliseconds<0 &&
                Effect.RemainingActions>0))
            Label+=FString::Printf(TEXT(" · %lld eligible actions"),static_cast<long long>(Effect.RemainingActions));
        if (Definition->Mechanic==EOGNativeEffectMechanic::Barrier || Definition->Mechanic==EOGNativeEffectMechanic::OverhealBarrier ||
            Definition->Mechanic==EOGNativeEffectMechanic::OverflowHp)
            Label+=(Definition->Mechanic==EOGNativeEffectMechanic::OverflowHp?TEXT(" · Extra vitality "):TEXT(" · Barrier "))+
                FOGUiNumberFormatter::Format(Effect.BarrierRemaining,true,false);
        Labels.Add(MoveTemp(Label));
    }
    return FString::Join(Labels,TEXT("   •   "));
}
bool UOGNativeBattleWidget::CoversCombatPoint(const FVector2D& NormalizedPoint) const
{
    if (!IsInViewport() || !IsVisible()) return false;
    if (AppliedSurface!=EBattleSurface::Turn && AppliedSurface!=EBattleSurface::World) return true;
    const auto& Root=GetCachedGeometry();
    const FVector2D Size=Root.GetLocalSize();
    if (Size.X<=0. || Size.Y<=0. || NormalizedPoint.ContainsNaN()) return true;
    const auto Point=Root.LocalToAbsolute(Size*NormalizedPoint);
    for (const UWidget* Layer:{HeaderFrame.Get(),ActionFrame.Get(),TargetFrame.Get(),TimelineFrame.Get(),PartyFrame.Get()})
    {
        if (!Layer || !Layer->IsVisible()) continue;
        const auto& Bounds=Layer->GetCachedGeometry();
        const FVector2D Extent=Bounds.GetLocalSize();
        if (Extent.X<=0. || Extent.Y<=0. || Bounds.IsUnderLocation(Point)) return true;
    }
    return false;
}

void UOGNativeBattleWidget::ApplyCombatLayout(EBattleSurface Surface)
{
    if (!ActionPanelSlot || !HeaderPanelSlot || !TargetPanelSlot || !TimelinePanelSlot || !PartyPanelSlot) return;
    const bool bTurn=Surface==EBattleSurface::Turn, bWorld=Surface==EBattleSurface::World;
    const bool bFormation=Surface==EBattleSurface::Formation;
    const bool bMirror=(bWorld || bTurn) && Character.IsValid() && Character->GetLeftHandedControls();
    const FIntPoint Size(FMath::RoundToInt(ViewWidth),FMath::RoundToInt(ViewHeight));
    if (AppliedExtent==Size && AppliedSurface==Surface && bAppliedMirror==bMirror) return;
    const bool bChangedSurface=AppliedSurface!=Surface;
    AppliedExtent=Size; AppliedSurface=Surface; bAppliedMirror=bMirror;
    const float W=FMath::Max(1.f,ViewWidth),H=FMath::Max(1.f,ViewHeight);
    const float Edge=FMath::Clamp(FMath::Min(W,H)*.02f,4.f,14.f),Gap=6.f;
    const float StripH=bTurn?FMath::Clamp(H*.075f,33.f,46.f):0.f;
    const bool bWide=W>H && W>=560.f;
    const float StripBottom=Edge+(bTurn?StripH+Gap:0.f);
    auto Place=[&](UCanvasPanelSlot* Slot,float X,float Y,float Width,float Height)
    {
        const float L=FMath::Clamp(X,0.f,W),T=FMath::Clamp(Y,0.f,H);
        const float R=FMath::Clamp(X+Width,L,W),B=FMath::Clamp(Y+Height,T,H);
        if (Slot==PartyPanelSlot.Get()) PartyMaximumBottom=B/H;
        Slot->SetAnchors(FAnchors(L/W,T/H,R/W,B/H));
        Slot->SetOffsets(FMargin(0));
    };
    auto Actions=[&](float X,float Y,float Width,float Height)
    {
        Place(ActionPanelSlot,X,Y,Width,Height);
        CommandContentWidth=FMath::Max(1.f,Width-32.f);
        FeedbackBounds->SetMaxDesiredHeight(FMath::Clamp((Height-12.f)*.28f,28.f,80.f));
    };
    auto Cards=[&](float X,float Y,float Width,float Height)
    {
        Place(TargetPanelSlot,X,Y,Width,Height);
        TargetContentWidth=FMath::Max(1.f,Width-28.f);
    };
    if (!bWorld) PartyFrame->SetVisibility(ESlateVisibility::Collapsed);
    if (bChangedSurface)
    {
        PartyList->ScrollToStart();
        DetailScroll->ScrollToStart();
        FeedbackScroll->ScrollToStart();
        Targets->ScrollToStart();
        ActionScroll->ScrollToStart();
    }
    TargetFrame->SetVisibility((bTurn || bWorld || bFormation)?
        ESlateVisibility::SelfHitTestInvisible:ESlateVisibility::Collapsed);
    Targets->SetOrientation(bFormation?Orient_Horizontal:Orient_Vertical);
    if (!bTurn) TimelineFrame->SetVisibility(ESlateVisibility::Collapsed);
    else
    {
        const float Width=FMath::Min(W-2.f*Edge,bWide?W*.70f:620.f);
        Place(TimelinePanelSlot,(W-Width)*.5f,Edge,Width,StripH);
    }
    if (!bTurn && !bWorld)
    {
        // Only a deliberate editor, a result or interrupted encounter takes
        // over the playfield. Formation retains its own horizontal lane strip.
        const float Width=W*.96f,L=(W-Width)*.5f;
        const float Head=FMath::Min(FMath::Clamp(H*.15f,64.f,105.f),H*.25f);
        Place(HeaderPanelSlot,L,Edge,Width,Head);
        float Top=Edge+Head+Gap;
        if (bFormation)
        {
            const float CardsH=FMath::Min(132.f,H*.32f);
            Cards(L,Top,Width,CardsH);
            Top+=CardsH+Gap;
        }
        Actions(L,Top,Width,FMath::Max(1.f,H-Edge-Top));
        return;
    }

    if (bWide)
    {
        // Leave the central ground and character silhouettes open. Mirror
        // the entire interaction side without crossing the movement stick.
        const float Info=FMath::Clamp(W*.30f,212.f,392.f);
        const float Rail=FMath::Clamp(W*.315f,216.f,428.f);
        // Keep the two Companion tabs upper-right even when the dominant
        // action hand changes. In left-handed World mode the resource and
        // target stack stays above, not behind, the action buttons.
        const float Left=bMirror && !bWorld?W-Edge-Info:Edge;
        const float Right=bMirror?Edge:W-Edge-Rail;
        const float Top=StripBottom;
        const float CommandsH=FMath::Min(H-Edge-Top,bWorld?H*.59f:H*.83f);
        const float ActionY=H-Edge-CommandsH;
        const float Bottom=bWorld?(bMirror?ActionY-Gap:H*.48f):H-Edge;
        if (bWorld)
        {
            PartyContentWidth=FMath::Max(1.f,Rail-24.f);
            Place(PartyPanelSlot,W-Edge-Rail,Top,Rail,FMath::Max(1.f,FMath::Min(160.f,ActionY-Top-Gap)));
        }
        const float Room=FMath::Max(1.f,Bottom-Top-Gap);
        const float Head=FMath::Min(bWorld?Room*.48f:Room*.40f,FMath::Clamp(H*.24f,82.f,143.f));
        Place(HeaderPanelSlot,Left,Top,Info,Head);
        Cards(Left,Top+Head+Gap,Info,Room-Head);
        Actions(Right,ActionY,Rail,CommandsH);
    }
    else
    {
        const float Width=W-2.f*Edge;
        const float Head=FMath::Min(FMath::Clamp(H*.135f,78.f,124.f),H*.22f);
        const float SideWidth=bWorld?(Width-Gap)*.5f:Width;
        Place(HeaderPanelSlot,Edge,StripBottom,SideWidth,Head);
        const float Top=StripBottom+Head+Gap;
        Cards(Edge,Top,SideWidth,FMath::Max(1.f,H*.455f-Top));
        if (bWorld)
        {
            PartyContentWidth=FMath::Max(1.f,SideWidth-20.f);
            Place(PartyPanelSlot,W-Edge-SideWidth,StripBottom,SideWidth,FMath::Min(188.f,H*.43f));
        }
        const float Rail=bWorld?Width*.49f:Width*.82f;
        const float CommandsH=H*(bWorld?.34f:.385f);
        Actions(bMirror?Edge:W-Edge-Rail,H-Edge-CommandsH,Rail,CommandsH);
    }
}
void UOGNativeBattleWidget::AddTargetCard(const FOGEntityId& UnitId,const FString& Name,const FString& Context,const FString& Vitality,
    int32 Index,FName Action,bool Enabled,bool Selected,TOptional<float> KnownHealth,const FString& StatusLabel)
{
    FOGNativeBattlePanel::FRow* Row=nullptr;
    if (LiveRail && LiveRail->bUpdating)
    {
        auto& Items=LiveRail->Cards;
        auto* Existing=Items.Match(*Targets,FOGNativeBattlePanel::EKind::Target);
        auto* Prior=Existing?Existing->Control.Get():nullptr;
        auto* Inspect=Existing?Existing->Inspect.Get():nullptr;
        auto* Status=Inspect && Inspect->GetChildrenCount()==1?Cast<UTextBlock>(Inspect->GetChildAt(0)):nullptr;
        const bool bCritical=KnownHealth.IsSet() && KnownHealth.GetValue()<=.25f;
        if (Prior && !Prior->IsPressed() && Prior->PresentedTarget==UnitId && Prior->TargetIndex==Index &&
            Prior->Command==Action && Prior->GetIsEnabled()==Enabled && Existing->bSelected==Selected &&
            Existing->Title.IsValid() && Existing->Subtitle.IsValid() && Existing->Value.IsValid() &&
            Existing->bMeter==KnownHealth.IsSet() && Existing->bCritical==bCritical &&
            (!KnownHealth.IsSet() || Existing->Meter.IsValid()) && Existing->bInspect==(!StatusLabel.IsEmpty()) &&
            (StatusLabel.IsEmpty() || (Status && !Inspect->IsPressed() && Inspect->PresentedTarget==UnitId)))
        {
            ++Items.Cursor;
            StampButton(*Prior);
            Existing->SetText(*Existing->Title.Get(),Name);
            Existing->SetText(*Existing->Subtitle.Get(),Context);
            Existing->SetText(*Existing->Value.Get(),Vitality);
            if (KnownHealth.IsSet()) Existing->Meter->SetPercent(KnownHealth.GetValue());
            if (Inspect && Status)
            {
                StampButton(*Inspect);
                Existing->SetText(*Status,StatusLabel);
            }
            return;
        }
        Row=&Items.Append(*Targets,FOGNativeBattlePanel::EKind::Target);
        Row->bSelected=Selected;
        Row->bCritical=bCritical; Row->bMeter=KnownHealth.IsSet();
        Row->bInspect=!StatusLabel.IsEmpty();
    }
    auto* Group=WidgetTree->ConstructWidget<UHorizontalBox>();
    Targets->AddChild(Group);
    const float DetailWidth=StatusLabel.IsEmpty()?0.f:FMath::Min(118.f,TargetContentWidth*.365f);
    auto* Bounds=WidgetTree->ConstructWidget<USizeBox>();
    Bounds->SetWidthOverride(FMath::Max(1.f,TargetContentWidth-DetailWidth));
    Bounds->SetMinDesiredHeight(76.f);
    Group->AddChild(Bounds);
    auto* Button=WidgetTree->ConstructWidget<UOGNativeBattleButton>();
    Button->Screen=this; Button->Command=Action; Button->TargetIndex=Index; Button->SetIsEnabled(Enabled);
    Button->SetTouchMethod(EButtonTouchMethod::PreciseTap);
    StampButton(*Button);
    Button->OnClicked.AddDynamic(Button,&UOGNativeBattleButton::Invoke); FOGNativeUiStyle::SkinButton(*Button);
    auto* Column=WidgetTree->ConstructWidget<UVerticalBox>();
    const auto Text=[&](const FString& Value,int32 Size,const FLinearColor& Color)
    {
        auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Value));
        Label->SetFont(BattleFont(Size)); Label->SetAutoWrapText(true); Label->SetColorAndOpacity(Color);
        Label->SetWrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
        Column->AddChildToVerticalBox(Label)->SetPadding(FMargin(0,1));
        return Label;
    };
    auto* Title=Text(Name,17,Selected?Gold:Pale);
    auto* Subtitle=Text(Context,13,Selected?Gold:FLinearColor(.68f,.67f,.72f,1));
    auto* Value=Text(Vitality,14,Pale);
    if (Row)
    {
        Row->Root=Group; Row->Control=Button;
        Row->Title=Title; Row->Subtitle=Subtitle; Row->Value=Value;
    }
    if (KnownHealth.IsSet())
    {
        auto* Meter=WidgetTree->ConstructWidget<UProgressBar>(); Meter->SetPercent(KnownHealth.GetValue());
        if (Row) Row->Meter=Meter;
        Meter->SetFillColorAndOpacity(KnownHealth.GetValue()<=.25f?FLinearColor(.82f,.25f,.30f,1):FLinearColor(.28f,.72f,.60f,1));
        Meter->SetVisibility(ESlateVisibility::HitTestInvisible);
        auto* Line=WidgetTree->ConstructWidget<USizeBox>(); Line->SetHeightOverride(4); Line->AddChild(Meter);
        Column->AddChildToVerticalBox(Line)->SetPadding(FMargin(0,3));
    }
    if (auto* Slot=Cast<UButtonSlot>(Button->AddChild(Column))) Slot->SetPadding(FMargin(10,8));
    Bounds->AddChild(FOGNativeUiStyle::Surface(*WidgetTree,Button,EOGNativeSurface::Action,Selected));
    // Inspection is independent of targeting, even on an opponent turn. Never
    // use a long press or route it through the selection / command handlers.
    if (!StatusLabel.IsEmpty())
    {
        auto* Inspect=AddButton(Group,StatusLabel,TEXT("View known effects without changing targets."),
            TEXT("observe_target"),Index,true,false,DetailWidth);
        if (Row) Row->Inspect=Inspect;
    }
}
void UOGNativeBattleWidget::ShowWorldParty(const FOGTurnBattle& Battle,
    const UOGGate12RulerSessionSubsystem& Session,AOGWorldPrototypeCharacter& Body)
{
    if (!LiveRail || !LiveRail->bUpdating || !PartyFrame || !PartyList) return;
    const auto& State=Battle.GetState();
    auto* Party=Body.FindComponentByClass<UOGWorldPartyRuntimeComponent>();
    auto* Execution=GetWorld()?GetWorld()->GetSubsystem<UOGWorldPartyExecutionSubsystem>():nullptr;
    auto* Player=GetOwningPlayer();
    if (!Party || !Execution || !Player || Player->GetPawn()!=&Body || !Body.IsLocallyControlled() ||
        State.ExecutionMode!=EOGCombatExecutionMode::World || State.Status!=EOGTurnBattleStatus::Running ||
        State.WorldPartyRulerId!=Session.BoundRulerId || State.WorldPartyControlledId!=RenderedSource ||
        State.bWorldPartyRulerDefeatTerminal || State.WorldPartyMembers.Num()<2 ||
        State.WorldPartyMembers.Num()!=Body.GetPartySlotCountForHud() ||
        Body.GetPartySlotEntityForHud(Body.GetControlledPartySlotForHud())!=RenderedSource) return;

    // Only project the two actual companions in the current immediate party.
    // Never substitute surrounding allies, guessed portraits or a stale slot.
    TArray<int32> Slots;
    TSet<FOGEntityId> Seen;
    for (int32 I=0;I<Body.GetPartySlotCountForHud();++I)
    {
        const auto Id=Body.GetPartySlotEntityForHud(I);
        if (!Id.IsValid() || !State.WorldPartyMembers.Contains(Id) || Seen.Contains(Id)) return;
        Seen.Add(Id);
        if (Id!=RenderedSource) Slots.Add(I);
    }
    if (Slots.IsEmpty() || Slots.Num()>2) return;
    auto& Items=LiveRail->Party;
    const bool bInput=Body.IsFoundationWorldInputAllowed() && !bSubmittingParty && !DetailsBattle.IsValid();
    for (const int32 Slot:Slots)
    {
        const auto Member=Body.GetPartySlotEntityForHud(Slot);
        const auto* Unit=State.Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Member;});
        if (!Unit) continue;
        FOGWorldPartyChoiceReview Review;
        const bool bAvailable=bInput && Execution->ReadPlayerChoice(*Party,Slot,Review);
        const bool bSwitch=bAvailable && Review.bSwitchWindow;
        const bool bAssist=bAvailable && Review.HasAssist();
        const FString Name=Body.GetPartySlotNameForHud(Slot);
        const TCHAR* StateText=!Unit->IsAlive()?TEXT("Defeated"):
            bSwitch?(Review.OutgoingCast.IsValid()?TEXT("Interrupt & switch"):TEXT("Switch")):
            bAvailable?TEXT("Switch locked"):TEXT("Unavailable");
        const FString Label=Name+TEXT("\n")+StateText;
        const bool bOwned=Member==Session.BoundRulerId || Session.OwnedRoster.ContainsByPredicate([&](const auto& Entry)
        {
            return Entry.IdentityId==Unit->IdentityId && Entry.Manifestations.ContainsByPredicate(
                [&](const auto& Copy){return Copy.ManifestationId==Member;});
        });
        const bool bMeter=bOwned && Unit->Stats.MaxHp.GetSign()>0;
        const float Fraction=bMeter?HealthFraction(Unit->CurrentHp,Unit->Stats.MaxHp):0.f;
        const bool bCritical=bMeter && Fraction<=.25f;
        auto* Existing=Items.Match(*PartyList,FOGNativeBattlePanel::EKind::Target);
        auto* Prior=Existing?Existing->Control.Get():nullptr;
        auto* Quick=Existing?Existing->Inspect.Get():nullptr;
        const bool bSame=Prior && !Prior->IsPressed() && Prior->TargetIndex==Slot &&
            Prior->PresentedTarget==Member && Prior->GetIsEnabled()==bSwitch && Existing->Title.IsValid() &&
            Existing->bMeter==bMeter && (!bMeter || Existing->Meter.IsValid()) && Existing->bCritical==bCritical &&
            Existing->bInspect==bAssist && (!bAssist || (Quick && !Quick->IsPressed())) &&
            (!bAvailable?!Prior->PresentedParty:(Prior->PresentedParty &&
                Review.SameMember(*Prior->PresentedParty) && Review.OutgoingCast==Prior->PresentedParty->OutgoingCast &&
                (!bAssist || Review.SameAssist(*Prior->PresentedParty))));
        if (bSame)
        {
            ++Items.Cursor;
            StampButton(*Prior);
            Existing->SetText(*Existing->Title.Get(),Label);
            if (bMeter) Existing->Meter->SetPercent(Fraction);
            if (Quick) StampButton(*Quick);
            continue;
        }
        auto& Row=Items.Append(*PartyList,FOGNativeBattlePanel::EKind::Target);
        auto* Column=WidgetTree->ConstructWidget<UVerticalBox>();
        auto* Group=WidgetTree->ConstructWidget<UHorizontalBox>();
        PartyList->AddChild(Column);
        Column->AddChildToVerticalBox(Group)->SetPadding(FMargin(0.f,1.f));
        Row.Root=Column; Row.bInspect=bAssist; Row.bMeter=bMeter; Row.bCritical=bCritical;
        const float QuickWidth=bAssist?FMath::Min(68.f,FMath::Max(48.f,PartyContentWidth*.27f)):0.f;
        auto* Select=AddButton(Group,Label,TEXT("Take control with this party member."),
            TEXT("screen_party_switch"),Slot,bSwitch,false,FMath::Max(1.f,PartyContentWidth-QuickWidth));
        Select->PresentedTarget=Member;
        if (bAvailable) Select->PresentedParty=MakeShared<FOGWorldPartyChoiceReview>(MoveTemp(Review));
        Row.Control=Select;
        const auto Compact=[](UOGNativeBattleButton& Control)
        {
            auto* LabelText=Cast<UTextBlock>(Control.GetChildAt(0));
            if (LabelText)
            {
                LabelText->SetFont(BattleFont(14));
                if (auto* Child=Cast<UButtonSlot>(LabelText->Slot)) Child->SetPadding(FMargin(6.f,3.f));
            }
            return LabelText;
        };
        Row.Title=Compact(*Select);
        if (bAssist)
        {
            Quick=AddButton(Group,TEXT("QTE"),TEXT("Call this companion’s ready assist."),
                TEXT("screen_party_assist"),Slot,true,true,QuickWidth);
            Quick->PresentedTarget=Member;
            Quick->PresentedParty=Select->PresentedParty;
            Compact(*Quick);
            Row.Inspect=Quick;
        }
        if (bMeter)
        {
            auto* Meter=WidgetTree->ConstructWidget<UProgressBar>();
            Meter->SetPercent(Fraction);
            Meter->SetFillColorAndOpacity(bCritical?FLinearColor(.82f,.25f,.30f,1):FLinearColor(.28f,.72f,.60f,1));
            Meter->SetVisibility(ESlateVisibility::HitTestInvisible);
            auto* Line=WidgetTree->ConstructWidget<USizeBox>(); Line->SetHeightOverride(3); Line->AddChild(Meter);
            Column->AddChildToVerticalBox(Line); Row.Meter=Meter;
        }
    }
    if (Items.Cursor>0)
    {
        const float H=FMath::Max(ViewHeight,1.f);
        auto Anchors=PartyPanelSlot->GetAnchors();
        const double End=FMath::Min(static_cast<double>(PartyMaximumBottom),
            Anchors.Minimum.Y+(Items.Cursor==1?82.0:160.0)/H);
        if (!FMath::IsNearlyEqual(static_cast<double>(Anchors.Maximum.Y),End))
        {
            Anchors.Maximum.Y=End;
            PartyPanelSlot->SetAnchors(Anchors);
        }
        PartyFrame->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    }
}

void UOGNativeBattleWidget::InvokeWorldParty(const UOGNativeBattleButton& Button)
{
    if (bSubmittingParty || !Character.IsValid() || !Button.PresentedParty || DetailsBattle.IsValid() ||
        AppliedSurface!=EBattleSurface::World || !Character->IsFoundationWorldInputAllowed()) return;
    const auto Review=Button.PresentedParty;
    const bool bAssist=Button.Command==TEXT("screen_party_assist");
    if ((!bAssist && Button.Command!=TEXT("screen_party_switch")) ||
        (bAssist?!Review->HasAssist():!Review->bSwitchWindow)) return;
    auto* Player=GetOwningPlayer();
    auto* Execution=GetWorld()?GetWorld()->GetSubsystem<UOGWorldPartyExecutionSubsystem>():nullptr;
    auto* Party=Review->Party.Get();
    if (!Player || Player->GetPawn()!=Character.Get() || !Party || !Execution ||
        Review->PlayerBody.Get()!=Character.Get() || Review->Battle!=Button.PresentedBattle ||
        Review->Controlled!=Button.PresentedSource || Review->Slot!=Button.TargetIndex ||
        Review->Member!=Button.PresentedTarget)
    {
        LastActionMessage=TEXT("The party has changed. Choose a member again.");
        Signature.Reset(); Refresh(); return;
    }
    FString Error;
    // Possession can change synchronously. Retain only the review across
    // dispatch; never dereference the outgoing control or battle afterward.
    bool bAccepted=false;
    {
        TGuardValue<bool> Dispatch(bSubmittingParty,true);
        bAccepted=Execution->SubmitPlayerChoice(*Party,*Review,bAssist,Error);
    }
    if (!IsInViewport() || !Character.IsValid() || Character.Get()!=Review->PlayerBody.Get()) return;
    Signature.Reset();
    if (!IsValid(Player) || Player->GetPawn()!=Character.Get())
    { SetVisibility(ESlateVisibility::Collapsed); return; }
    LastActionMessage=bAccepted?FString():(bAssist?
        FString(TEXT("The assist is no longer available. Check the party and try again.")):
        FString(TEXT("Couldn’t switch now. Check the selected party member and current action.")));
    Refresh();
}

bool UOGNativeBattleWidget::CloseAbilityDetails(bool bRestoreScroll)
{
    if (!DetailsBattle.IsValid()) return false;
    DetailsBattle={}; DetailsUnit={}; DetailsVersion={};
    if (ActionScroll) ActionScroll->SetScrollOffset(bRestoreScroll?PreDetailsOffset:0.f);
    Signature.Reset();
    return true;
}

void UOGNativeBattleWidget::AddAbilityReadout(const FString& Title,const FString& Facts,
    const FString& State,float Width)
{
    FOGNativeBattlePanel::FRow* Row=nullptr;
    if (LiveRail && LiveRail->bUpdating)
    {
        auto& Items=LiveRail->Actions;
        auto* Existing=Items.Match(*Commands,FOGNativeBattlePanel::EKind::Readout);
        if (Existing && Existing->Title.IsValid() && Existing->Subtitle.IsValid() && Existing->Value.IsValid())
        {
            ++Items.Cursor;
            Existing->SetText(*Existing->Title.Get(),Title);
            Existing->SetText(*Existing->Subtitle.Get(),Facts);
            Existing->SetText(*Existing->Value.Get(),State);
            Existing->Subtitle->SetVisibility(Facts.IsEmpty()?ESlateVisibility::Collapsed:ESlateVisibility::HitTestInvisible);
            Existing->Value->SetVisibility(State.IsEmpty()?ESlateVisibility::Collapsed:ESlateVisibility::HitTestInvisible);
            return;
        }
        Row=&Items.Append(*Commands,FOGNativeBattlePanel::EKind::Readout);
    }
    auto* Column=WidgetTree->ConstructWidget<UVerticalBox>();
    const auto Line=[&](const FString& Value,int32 Size,const FLinearColor& Color)
    {
        auto* Label=WidgetTree->ConstructWidget<UTextBlock>();
        Label->SetVisibility(Value.IsEmpty()?ESlateVisibility::Collapsed:ESlateVisibility::HitTestInvisible);
        Label->SetText(FText::FromString(Value)); Label->SetFont(BattleFont(Size));
        Label->SetColorAndOpacity(Color); Label->SetAutoWrapText(true);
        Label->SetWrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
        Label->SetWrapTextAt(FMath::Max(1.f,Width-24.f));
        Column->AddChildToVerticalBox(Label)->SetPadding(FMargin(10.f,4.f));
        return Label;
    };
    auto* TitleText=Line(Title,17,Gold);
    auto* FactText=Line(Facts,15,Pale);
    auto* StateText=Line(State,14,FLinearColor(.80f,.77f,.86f,1));
    auto* Bounds=WidgetTree->ConstructWidget<USizeBox>();
    if (Row)
    {
        Row->Root=Bounds; Row->Title=TitleText; Row->Subtitle=FactText; Row->Value=StateText;
    }
    Bounds->SetWidthOverride(Width); Bounds->SetVisibility(ESlateVisibility::HitTestInvisible);
    Bounds->AddChild(FOGNativeUiStyle::Surface(*WidgetTree,Column,EOGNativeSurface::Panel));
    Commands->AddChild(Bounds);
}

void UOGNativeBattleWidget::Refresh()
{
    const FString ThemeSignatureBefore=Signature;
    bool bNeedsTreeRefresh=true;
    ON_SCOPE_EXIT { if (bNeedsTreeRefresh && Signature!=ThemeSignatureBefore) if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this); };

    if (!Heading || bSubmittingParty) return;
    const FText PreviousFeedback=Feedback->GetText();
    ON_SCOPE_EXIT
    {
        const FText Next=Feedback->GetText();
        FeedbackBounds->SetVisibility(Next.IsEmpty()?ESlateVisibility::Collapsed:ESlateVisibility::SelfHitTestInvisible);
        if (!Next.EqualTo(PreviousFeedback)) FeedbackScroll->ScrollToStart();
    };
    if (const auto* PC=GetOwningPlayer())
        if (const auto* Hud=Cast<AOGWorldPresentationHud>(PC->GetHUD()); Hud && Hud->HasTargetInspection()) return;
    if (!Character.IsValid())
    { CloseAbilityDetails(false); bEditingTactics=false; ResetTacticsEditor(); SetVisibility(ESlateVisibility::Collapsed); return; }
    auto* Body=Character.Get();
    const auto* GI=Body->GetGameInstance();
    const auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Core || !Core->IsCoreReady() || !Battle || !Session ||
        Core->GetOwnedBattleRulerId()!=Session->BoundRulerId ||
        Battle->GetState().Status==EOGTurnBattleStatus::NotStarted)
    { CloseAbilityDetails(false); bEditingTactics=false; ResetTacticsEditor(); CloseTurnInspection(); SetVisibility(ESlateVisibility::Collapsed); return; }
    const auto& State=Battle->GetState();
    if (DetailsBattle.IsValid() && (DetailsBattle!=State.BattleId || bEditingTactics || bShowingRulerCommands ||
        InspectedBattle.IsValid() || State.Status!=EOGTurnBattleStatus::Running ||
        bDetailsWorld!=(State.ExecutionMode==EOGCombatExecutionMode::World))) CloseAbilityDetails(false);
    if (bEditingTactics && (State.ExecutionMode!=EOGCombatExecutionMode::Turn ||
        State.Status!=EOGTurnBattleStatus::Running || (TacticsBattle.IsValid() && TacticsBattle!=State.BattleId)))
    { bEditingTactics=false; ResetTacticsEditor(); Signature.Reset(); }
    RenderedSource=FOGEntityId(); RenderedVersion=FOGContentId();
    // Choose the visible surface only after resolving the live encounter and its inspector.
    if (RulerCommandBattle != State.BattleId || State.ExecutionMode != EOGCombatExecutionMode::Turn)
    {
        bShowingRulerCommands = false;
        RulerCommandFocus = FOGEntityId();
        RulerCommandBattle = State.BattleId;
    }
    if (InspectedBattle.IsValid())
    {
        if (State.BattleId == InspectedBattle && Core->IsNativeTurnInspectionPaused())
        {
            ApplyCombatLayout(EBattleSurface::Formation);
            RenderFormationInspection(*Battle, *Session, *Core);
            return;
        }
        CloseTurnInspection();
    }
    if (State.Status==EOGTurnBattleStatus::Completed)
    {
        bEditingTactics=false;
        ApplyCombatLayout(EBattleSurface::Result);
        if (TimelineFrame) TimelineFrame->SetVisibility(ESlateVisibility::Collapsed);
        const auto& Outcome=Core->GetLastNativeBattleOutcome();
        if (Outcome.BattleId!=State.BattleId || !Outcome.CompletionEventId.IsValid() || DismissedResultReceipt==Outcome.CompletionEventId)
        { SetVisibility(ESlateVisibility::Collapsed); return; }
        SetVisibility(ESlateVisibility::SelfHitTestInvisible);
        PresentedResultBattle=State.BattleId;
        PresentedResultReceipt=Outcome.CompletionEventId;
        const FString ResultKey=TEXT("result|")+State.BattleId.ToString()+TEXT("|")+
            Outcome.CompletionEventId.ToString()+FString::Printf(TEXT("|%d|%d"),FMath::RoundToInt(ViewWidth),
                FMath::RoundToInt(ViewHeight))+LastActionMessage;
        if (Signature==ResultKey) return;
        Signature=ResultKey; LiveButtons.Reset(); Targets->ClearChildren(); Commands->ClearChildren();
        Heading->SetText(FText::FromString(!Outcome.bHasPlayerTeam?TEXT("ENCOUNTER COMPLETE"):Outcome.bVictory?TEXT("VICTORY"):TEXT("DEFEAT")));
        Resources->SetText(FText::GetEmpty());
        if (HealthBar) HealthBar->SetVisibility(ESlateVisibility::Collapsed);
        if (UltimateBar) UltimateBar->SetVisibility(ESlateVisibility::Collapsed);
        FString ResultFeedback = Outcome.RewardEventIds.IsEmpty() ? TEXT("Encounter complete.") : TEXT("Rewards saved.");
        if (Battle->GetLog().IsRecapPartial())
            ResultFeedback += TEXT(" Some totals from before recovery are unavailable.");
        if (!LastActionMessage.IsEmpty()) ResultFeedback+=TEXT("\n")+LastActionMessage;
        Feedback->SetText(FText::FromString(ResultFeedback));
        const float Width=CommandContentWidth; Commands->SetWrapSize(Width);
        AddButton(Commands,TEXT("CONTINUE"),TEXT("Return to the World."),TEXT("screen_results_close"),INDEX_NONE,true,false,Width);
        AddButton(Commands,TEXT("RULER"),TEXT("Open your Ruler screen."),TEXT("screen_ruler"),INDEX_NONE,true,false,Width);
        AddButton(Commands,TEXT("COMBAT HISTORY"),TEXT("Review this encounter or an available replay."),TEXT("screen_results_history"),INDEX_NONE,true,false,Width);
        auto AddResultLine = [&](const FString& Line, const FLinearColor& Color)
        {
            auto* Bounds = WidgetTree->ConstructWidget<USizeBox>();
            Bounds->SetWidthOverride(Width);
            Bounds->SetMinDesiredHeight(40);
            auto* Text = WidgetTree->ConstructWidget<UTextBlock>();
            Text->SetFont(BattleFont(17));
            Text->SetColorAndOpacity(Color);
            Text->SetAutoWrapText(true);
            Text->SetText(FText::FromString(Line));
            Bounds->AddChild(Text);
            Commands->AddChildToWrapBox(Bounds);
        };
        for (const FString& Line : Outcome.RewardLines)
            AddResultLine(Line, Gold);
        // Contribution receipts exist in the shared log for both combat modes.
        TSet<FOGEntityId> OwnedResultUnits;
        {
            for (const FOGCombatUnitState& Unit : State.Units)
            {
                bool bOwned = false;
                FString Error;
                if (!Core->TryIsPlayerBattleParticipant(Unit.UnitEntityId, bOwned, Error) || !bOwned) continue;
                OwnedResultUnits.Add(Unit.UnitEntityId);
                const FString Name=OwnedCombatantName(Unit,*Session);
                const auto Totals = Battle->GetLog().GetContribution(Unit.UnitEntityId);
                AddResultLine(FString::Printf(TEXT("%s\nDamage %s   ·   Over time %s   ·   Healing %s"),
                    *Name, *FOGUiNumberFormatter::Format(Totals.DirectDamage, true, false),
                    *FOGUiNumberFormatter::Format(Totals.PeriodicDamage, true, false),
                    *FOGUiNumberFormatter::Format(Totals.Healing, true, false)), Pale);
            }
        }
        // Only retained player-owned events. Never display raw payloads or
        // infer opponent secrets, missing history or additional rewards.
        TArray<FString> Recent;
        const auto& Events=Battle->GetLog().GetEvents();
        for (int32 I=Events.Num()-1; I>=0 && Recent.Num()<12; --I)
        {
            const auto& Event=Events[I];
            if (!OwnedResultUnits.Contains(Event.SourceUnitId)) continue;
            const TCHAR* Verb=nullptr;
            switch (Event.Type)
            {
            case EOGCombatLogEventType::ActionResolved: Verb=Event.bInterrupt?TEXT("Interrupt resolved"):TEXT("Action resolved"); break;
            case EOGCombatLogEventType::ProjectileContact: Verb=TEXT("Projectile contact"); break;
            case EOGCombatLogEventType::FieldProjectileIntercepted: Verb=TEXT("Projectile intercepted"); break;
            case EOGCombatLogEventType::EffectResisted: Verb=TEXT("Effect resisted"); break;
            case EOGCombatLogEventType::FieldStarted: Verb=TEXT("Field created"); break;
            default: continue;
            }
            const auto* Unit=State.Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Event.SourceUnitId;});
            if (!Unit) continue;
            FString Line=OwnedCombatantName(*Unit,*Session)+TEXT(" · ")+Verb;
            FOGNativeUiLabel SkillLabel;
            if (Event.SkillId.IsValid() && UOGNativeUiContentDefinition::FindLabel(TEXT("ability"),Event.SkillId,SkillLabel))
                Line+=TEXT(" · ")+SkillLabel.Label.ToString();
            Recent.Add(MoveTemp(Line));
        }
        if (!Recent.IsEmpty())
        {
            AddResultLine(TEXT("Recent actions"),Gold);
            for (int32 I=Recent.Num()-1; I>=0; --I) AddResultLine(Recent[I],Pale);
        }
        return;
    }
    PresentedResultBattle={}; PresentedResultReceipt={};
    auto AddRecoveryControls=[&]()
    {
        if (bEditingTactics) { bEditingTactics=false; ResetTacticsEditor(); }
        if (TimelineFrame) TimelineFrame->SetVisibility(ESlateVisibility::Collapsed);
        ApplyCombatLayout(EBattleSurface::Recovery);
        const float Width=CommandContentWidth;
        Commands->SetWrapSize(Width);
        if (State.ExecutionMode==EOGCombatExecutionMode::Turn)
        {
            AddButton(Commands,Core->IsPlayerTurnAutoEnabled()?TEXT("Auto: On"):TEXT("Auto: Off"),
                TEXT("Toggle native turn automation."),TEXT("screen_auto"),INDEX_NONE,
                true,Core->IsPlayerTurnAutoEnabled(),Width);
            if (RenderedSource.IsValid())
                AddButton(Commands,TEXT("Tactics"),TEXT("Use an available teammate's kit."),
                    TEXT("screen_tactics"),INDEX_NONE,true,false,Width);
        }
        AddButton(Commands,TEXT("Pause"),TEXT("Open pause controls."),TEXT("screen_pause"),INDEX_NONE,true,false,Width);
        AddButton(Commands,TEXT("Settings"),TEXT("Open settings."),TEXT("screen_settings"),INDEX_NONE,true,false,Width);
    };
    FOGEntityId Controlled; FString ControlError; AActor* ActualSourceBody=nullptr;
    if (!Body->ReadPlayerBattleCommandSource(Controlled,ActualSourceBody,ControlError))
    {
        CloseAbilityDetails(false);
        SetVisibility(ESlateVisibility::SelfHitTestInvisible);
        const FString RecoveryKey=TEXT("recovery|")+State.BattleId.ToString()+TEXT("|")+ControlError+
            FString::Printf(TEXT("|%d|%d|%d"),static_cast<int32>(State.ExecutionMode),
                FMath::RoundToInt(ViewWidth),FMath::RoundToInt(ViewHeight))+
            (Core->IsPlayerTurnAutoEnabled()?TEXT("|auto"):TEXT("|manual"));
        if (Signature==RecoveryKey) return;
        Signature=RecoveryKey; LiveButtons.Reset();
        Heading->SetText(FText::FromString(TEXT("ENCOUNTER")));
        Feedback->SetText(FText::FromString(CombatFailure(ControlError)));
        Resources->SetText(FText::GetEmpty()); Targets->ClearChildren(); Commands->ClearChildren();
        if (HealthBar) HealthBar->SetVisibility(ESlateVisibility::Collapsed);
        if (UltimateBar) UltimateBar->SetVisibility(ESlateVisibility::Collapsed);
        AddRecoveryControls(); return;
    }
    const auto* Source=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Controlled;});
    if (!Source || !IsValid(ActualSourceBody))
    { CloseAbilityDetails(false); SetVisibility(ESlateVisibility::Collapsed); return; }
    if (DetailsBattle.IsValid() && (DetailsUnit!=Controlled || DetailsVersion!=Source->SkillSet.CurrentForm))
        CloseAbilityDetails(false);
    RenderedSource=Controlled; RenderedVersion=Source->SkillSet.CurrentForm;
    SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    const UOGTurnContactActionComponent* PendingContact =
        ActualSourceBody->FindComponentByClass<UOGTurnContactActionComponent>();
    const bool bPerformingAuthoredStrike = PendingContact &&
        PendingContact->IsAwaitingAuthoredContact();
    const bool WorldMode = State.ExecutionMode == EOGCombatExecutionMode::World;
    const int32 Acting = Battle->SelectNextActingUnitIndex();
    const FOGCombatUnitState* Opponent = !WorldMode && State.Units.IsValidIndex(Acting) &&
        State.Units[Acting].TeamIndex != Source->TeamIndex ? &State.Units[Acting] : nullptr;
    FOGVisibleBattleBodies VisibleBodies;
    if (!bEditingTactics) VisibleBodies.Gather(GetWorld(),State.BattleId);
    const FOGResolvedCombatAction* StagedIntent=nullptr;
    if (Opponent)
        if (const auto* Actor=VisibleBodies.CurrentBody(Opponent->UnitEntityId))
            if (const auto* Contact=Actor->FindComponentByClass<UOGTurnContactActionComponent>())
                StagedIntent=Contact->ReadStagedAction(State.BattleId,Opponent->UnitEntityId);
    int32 Resource=0,Charge=0; int64 OwnerActions=0;
    const bool bHasResources=Battle->ReadMechanismCommandResources(Source->UnitEntityId,Resource,Charge,OwnerActions);
    FString Key=State.BattleId.ToString()+Source->UnitEntityId.ToString()+
        FString::Printf(TEXT("|%lld|%d|%d|%lld|%d|%d|"),static_cast<long long>(Battle->GetLog().GetNextSequence()),
            Resource,Charge,static_cast<long long>(bEditingTactics ? 0 : Core->GetCanonicalWorldTick()/1000),
            FMath::RoundToInt(ViewWidth),FMath::RoundToInt(ViewHeight))+LastActionMessage;
    Key+=WorldMode?TEXT("|world|")+LexToString(State.WorldElapsedMilliseconds/100):FString(TEXT("|turn|"));
    const auto SelectedFocus=Body->ReadBattleCommandFocus(State.BattleId);
    for (const auto& Id:SelectedFocus) Key+=Id.ToString();
    const auto HeldCast=WorldMode?Battle->GetUnitWorldCast(Controlled):FOGEntityId();
    if (HeldCast.IsValid()) Key+=TEXT("|HELD:")+HeldCast.ToString();
    if (Core->IsNativeCombatHandoffPending()) Key+=TEXT("|HANDOFF");
    Key+=TEXT("|OBSERVED:")+LexToString(Body->TargetObservationRevisionForHud());
    Key+=TEXT("|OBSERVER:")+Session->BoundRulerId.ToString();
    Key+=bHasResources?TEXT("|METERS"):TEXT("|NO_METERS");
    Key+=TEXT("|KIT:")+LexToString(Battle->GetNativeAbilityRevision())+TEXT(":")+Source->SkillSet.CurrentForm.ToString();
    if (DetailsBattle.IsValid()) Key+=TEXT("|ABILITY_DETAILS");
    Key+=Core->NativeEncounterRecoveryStatus;
    Key+=Core->IsPlayerTurnAutoEnabled()?TEXT("|AUTO_ON"):TEXT("|AUTO_OFF");
    const bool bRulerCommandInProgress = Core->IsRulerTurnCommandStaged();
    if (bRulerCommandInProgress) Key += TEXT("|RULER_CONTACT");
    Key+=FString::Printf(TEXT("|RATE:%d"), Core->GetPlayerTurnTactics().PlaybackRate);
    if (bEditingTactics)
    {
        Key+=TEXT("|TACTICS:")+LexToString(Battle->GetNativeAbilityRevision());
        if (!(DisplayedTactics==Core->GetPlayerTurnTactics())) Signature.Reset();
    }
    Key+=Body->GetCinematicRepeatPolicy().ToString();
    if (bShowingRulerCommands) Key += TEXT("|RULER_COMMANDS|") + RulerCommandFocus.ToString();
    Key+=bPerformingAuthoredStrike ? TEXT("|AUTHORED_CONTACT_PENDING") :
        TEXT("|AUTHORED_CONTACT_IDLE");
    if (StagedIntent) Key += StagedIntent->ActionId.ToString();
    if (!bEditingTactics)
    {
        // Invalidation only. Replacement of a delayed body is reflected
        // even when the turn log is stationary. No actor ID reaches a label.
        Key+=TEXT("|bodies:")+LexToString(ActualSourceBody->GetUniqueID())+
            (ActualSourceBody->IsHidden()?TEXT(":hidden:"):TEXT(":visible:"));
        for (const auto& Unit:State.Units)
        {
            const auto* Claim=VisibleBodies.Claims.Find(Unit.UnitEntityId);
            const auto* Link=Claim?Claim->Get():nullptr;
            auto* Actor=Link?Link->GetOwner():nullptr;
            if (VisibleBodies.Ambiguous.Contains(Unit.UnitEntityId)) Key+=TEXT("!/");
            else if (!IsValid(Actor) || Actor->IsActorBeingDestroyed() || Actor->IsHidden() || !Link->IsRegistered())
                Key+=TEXT("-/");
            else Key+=LexToString(Link->GetUniqueID())+TEXT("/");
        }
    }
    if (Key==Signature) return;
    if (bEditingTactics)
    {
        Signature=Key;
        ApplyCombatLayout(EBattleSurface::Tactics);
        // The editor only reads actual owned kits; it needs neither an
        // actor scan nor a valid command set on the currently shown body.
        const float Offset=ActionScroll->GetScrollOffset();
        LiveButtons.Reset(); Targets->ClearChildren(); Commands->ClearChildren();
        if (TimelineFrame) TimelineFrame->SetVisibility(ESlateVisibility::Collapsed);
        if (HealthBar) HealthBar->SetVisibility(ESlateVisibility::Collapsed);
        if (UltimateBar) UltimateBar->SetVisibility(ESlateVisibility::Collapsed);
        Resources->SetText(FText::FromString(TEXT("Auto off · changes apply when saved")));
        const float PanelWidth=CommandContentWidth;
        Commands->SetWrapSize(PanelWidth);
        const int32 Count=PanelWidth>=580.f?3:PanelWidth>=378.f?2:1;
        ShowTurnTactics(*Battle,*Source,*Core,*Session,(PanelWidth-8.f*(Count-1))/Count);
        ActionScroll->SetScrollOffset(Offset);
        return;
    }
    FOGNativeBattleCommandSet Set; FString Error;
    if (!Body->ReadOwnedLuminousBattleCommands(Set,Error))
    {
        CloseAbilityDetails(false);
        // Recovery is a distinct sheet. Its signature cannot short-circuit
        // the next live attempt even if the battle log has not advanced.
        const FString MissingKey=TEXT("waiting|")+State.BattleId.ToString()+TEXT("|")+Controlled.ToString()+
            FString::Printf(TEXT("|%d|%d|%d"),static_cast<int32>(State.ExecutionMode),
                FMath::RoundToInt(ViewWidth),FMath::RoundToInt(ViewHeight))+CombatFailure(Error)+
            (Core->IsPlayerTurnAutoEnabled()?TEXT("|auto"):TEXT("|manual"));
        if (Signature==MissingKey) return;
        Signature=MissingKey;
        Heading->SetText(FText::FromString(TEXT("ENCOUNTER")));
        Feedback->SetText(FText::FromString(CombatFailure(Error)));
        Resources->SetText(FText::GetEmpty());
        HealthBar->SetVisibility(ESlateVisibility::Collapsed);
        UltimateBar->SetVisibility(ESlateVisibility::Collapsed);
        LiveButtons.Reset(); Targets->ClearChildren(); Commands->ClearChildren(); AddRecoveryControls(); return;
    }
    Signature=Key;
    ApplyCombatLayout(WorldMode?EBattleSurface::World:EBattleSurface::Turn);
    if (WorldMode) bEditingTactics=false;
    if (TimelineFrame)
    {
        if (WorldMode || bEditingTactics) TimelineFrame->SetVisibility(ESlateVisibility::Collapsed);
        else RefreshTurnTimeline(*Battle, *Session, *Source, Core->GetPlayerTurnTactics().PlaybackRate);
    }
    const bool Own=(WorldMode || (State.Units.IsValidIndex(Acting) && State.Units[Acting].UnitEntityId==Source->UnitEntityId)) &&
        Source->CanAct() && Body->IsFoundationWorldInputAllowed() &&
        !Core->IsNativeEncounterAwaitingWorldRebind() && !Core->IsNativeCombatHandoffPending() &&
        !bPerformingAuthoredStrike && !bRulerCommandInProgress;
    const FString ActorName=OwnedCombatantName(*Source,*Session);
    FString Caption=bPerformingAuthoredStrike?TEXT("ACTION IN PROGRESS"):
        WorldMode?TEXT("WORLD COMBAT"):Core->IsPlayerTurnAutoEnabled()?TEXT("AUTO COMBAT"):
        Own?TEXT("YOUR TURN"):Opponent?TEXT("OPPONENT TURN"):
        State.Units.IsValidIndex(Acting) && State.Units[Acting].UnitEntityId!=Controlled?
            TEXT("ALLY TURN"):TEXT("WAITING");
    if ((Own || WorldMode || bPerformingAuthoredStrike) && !ActorName.IsEmpty() && ActorName!=TEXT("Ally")) Caption+=TEXT(" · ")+ActorName;
    Heading->SetText(FText::FromString(Caption));
    FString ResourceText=FString::Printf(TEXT("HP %s / %s"),*FOGUiNumberFormatter::Format(Source->CurrentHp, true, true), *FOGUiNumberFormatter::Format(Source->Stats.MaxHp, true, true));
    if (bHasResources && Set.ResourceCap>0 && !Set.ResourceLabel.IsEmpty())
        ResourceText+=FString::Printf(TEXT("   |   %s %d / %d"),
            FOGContentId(Set.ResourceLabel).IsValid()?TEXT("Resource"):*Set.ResourceLabel,Resource,Set.ResourceCap);
    if (bHasResources && Set.ChargeCap>0)
        ResourceText+=FString::Printf(TEXT("   |   Ultimate %d%% / %d%%"),Charge,Set.ChargeCap);
    if (!bHasResources && (Set.ResourceCap>0 || Set.ChargeCap>0))
        ResourceText+=TEXT("   |   Gauge unavailable");
    for (const auto& Value:Source->BattleResources)
    {
        const FString Name=Value.DisplayName.ToString().TrimStartAndEnd();
        ResourceText+=FString::Printf(TEXT("   |   %s %lld / %lld"),
            Name.IsEmpty() || FOGContentId(Name).IsValid()?TEXT("Resource"):*Name,
            static_cast<long long>(Value.Value),static_cast<long long>(Value.Maximum));
    }
    if (WorldMode)
    {
        FOGWorldAbilityCastView Cast;
        if (Battle->ReadWorldCast(Battle->GetUnitWorldCast(Source->UnitEntityId),Cast))
            ResourceText+=FString::Printf(TEXT("   |   Action %.1f / %.1f s"),
                (State.WorldElapsedMilliseconds-Cast.StartedAtMilliseconds)/1000.0,
                (Cast.EndsAtMilliseconds-Cast.StartedAtMilliseconds)/1000.0);
    }
    const FString Status=OwnedEffects(*Battle,*Source);
    if (!Status.IsEmpty()) ResourceText+=TEXT("\n")+Status;
    if (StagedIntent)
    {
        FString Known;
        if (const auto* Store = Core->GetWorldStore(); Store && Store->IsOpen() && !Store->IsWriteTransactionActive())
            Known = OGCombatIntentKnowledge::ReadKnownIntent(*Store, Session->BoundRulerId, *Opponent, *StagedIntent);
        ResourceText += Known.IsEmpty() ? FString(TEXT("\nOpponent is preparing an unknown action.")) :
            TEXT("\nOpponent is preparing ") + Known + TEXT(".");
    }
    Resources->SetText(FText::FromString(ResourceText));
    if (HealthBar)
    {
        const float Fraction=HealthFraction(Source->CurrentHp,Source->Stats.MaxHp);
        HealthBar->SetVisibility(ESlateVisibility::HitTestInvisible);HealthBar->SetPercent(Fraction);
        HealthBar->SetFillColorAndOpacity(Fraction<=.25f?FLinearColor(.82f,.25f,.30f,1):FLinearColor(.28f,.72f,.60f,1));
    }
    if (UltimateBar)
    {
        UltimateBar->SetVisibility(bHasResources && Set.ChargeCap>0?ESlateVisibility::HitTestInvisible:ESlateVisibility::Collapsed);
        UltimateBar->SetPercent(bHasResources && Set.ChargeCap>0?FMath::Clamp(static_cast<float>(Charge)/Set.ChargeCap,0.f,1.f):0.f);
        UltimateBar->SetFillColorAndOpacity(UOGReactiveUiSubsystem::Find(this)?UOGReactiveUiSubsystem::Find(this)->GetPalette().Accent:Gold);
    }
    const FString Guidance=bPerformingAuthoredStrike?
        FString(TEXT("Your action can still be interrupted.")):!LastActionMessage.IsEmpty()?LastActionMessage:
        Own?FString(TEXT("Choose an ability. Select a target if needed.")):
        WorldMode?FString(TEXT("Waiting for an opening.")):
        Core->IsPlayerTurnAutoEnabled()?FString(TEXT("Auto is active. A manual action turns it off.")):
        FString(TEXT("Inspect abilities or check a combatant’s status."));
    Feedback->SetText(FText::FromString(Guidance));
    if (!Own && State.Units.IsValidIndex(Acting))
    {
        bool Executable=false; FString Missing;
        const auto& Next=State.Units[Acting];
        for (const auto& Skill:Next.SkillSet.ActiveSkills)
            if (Battle->HasNativeActionExecutor(Next,Skill,Missing)) { Executable=true; break; }
        if (!Executable)
            for (const auto& Ultimate:Next.SkillSet.GetUltimateSkills())
                if (Battle->HasNativeActionExecutor(Next,Ultimate,Missing)) { Executable=true; break; }
        if (!Executable) Feedback->SetText(FText::FromString(TEXT("This combatant cannot act with the content currently available.")));
    }
    if (Core->IsNativeEncounterAwaitingWorldRebind())
        Feedback->SetText(FText::FromString(CombatFailure(Core->NativeEncounterRecoveryStatus)));
    const float TargetOffset=Targets->GetScrollOffset(),ActionOffset=ActionScroll->GetScrollOffset();
    LiveButtons.Reset();
    if (bShowingRulerCommands)
    {
        LiveRail.Reset(); Targets->ClearChildren(); Commands->ClearChildren();
    }
    else
    {
        if (!LiveRail) LiveRail=MakeShared<FOGNativeBattlePanel>();
        LiveRail->Begin(*Targets,*Commands,*PartyList,State.BattleId,*Source,Battle->GetNativeAbilityRevision(),
            AppliedExtent,WorldMode,DetailsBattle.IsValid(),bAppliedMirror);
    }
    ON_SCOPE_EXIT
    {
        if (LiveRail && LiveRail->bUpdating)
        {
            LiveRail->Finish(*Targets,*Commands,*PartyList);
            if (LiveRail->Cards.bChanged) Targets->SetScrollOffset(TargetOffset);
            if (LiveRail->Actions.bChanged) ActionScroll->SetScrollOffset(ActionOffset);
            // Ongoing casts and cooldowns should not rescan every widget
            // in the application, or drop kinetic scrolling on the rail.
            bNeedsTreeRefresh=!WorldMode || LiveRail->Actions.bChanged || LiveRail->Cards.bChanged || LiveRail->Party.bChanged;
        }
        else
        {
            Targets->SetScrollOffset(TargetOffset);
            ActionScroll->SetScrollOffset(ActionOffset);
        }
    };
    if (WorldMode && !DetailsBattle.IsValid() && !Core->IsNativeEncounterAwaitingWorldRebind())
        ShowWorldParty(*Battle,*Session,*Body);
    if (!LiveRail || !LiveRail->Party.Cursor) PartyFrame->SetVisibility(ESlateVisibility::Collapsed);
    TSet<FOGEntityId> Bodies;
    // The exact possessed pawn can be the canonical control source without
    // a separate visual reservation. Never use it to cover a stale claim.
    if (ActualSourceBody==Body && !VisibleBodies.Claims.Contains(Controlled) &&
        Body->GetWorld()==GetWorld() && Body->IsLocallyControlled() && !Body->IsHidden() &&
        !Body->IsActorBeingDestroyed() && Source->Presence==EOGCombatPresence::Active)
        Bodies.Add(Controlled);
    for (const auto& Unit:State.Units)
    {
        if (Unit.Presence!=EOGCombatPresence::Active) continue;
        if (const auto* Visible=VisibleBodies.CurrentBody(Unit.UnitEntityId))
            if (Unit.UnitEntityId!=Source->UnitEntityId || ActualSourceBody==Visible)
                Bodies.Add(Unit.UnitEntityId);
    }
    for (int32 I=0;I<State.Units.Num();++I)
    {
        const auto& Unit=State.Units[I];
        const bool bDefeatedAlly=Unit.Presence==EOGCombatPresence::Defeated &&
            !Unit.IsAlive() && Unit.TeamIndex==Source->TeamIndex;
        const bool bCommandReserve = bShowingRulerCommands && Unit.TeamIndex == Source->TeamIndex &&
            Unit.Presence == EOGCombatPresence::Reserve && Unit.IsAlive();
        if (Unit.Presence!=EOGCombatPresence::Active && !bDefeatedAlly && !bCommandReserve) continue;
        const bool Selected = bShowingRulerCommands ? RulerCommandFocus == Unit.UnitEntityId :
            SelectedFocus.Contains(Unit.UnitEntityId);
        const bool Ally=Unit.TeamIndex==Source->TeamIndex;
        const FString Side=Unit.UnitEntityId==Source->UnitEntityId?TEXT("Controlled"):Ally?TEXT("Ally"):TEXT("Opponent");
        const bool Embodied=Bodies.Contains(Unit.UnitEntityId);
        const FString Suffix=bDefeatedAlly?TEXT(" · Defeated"):
            bCommandReserve?TEXT(" · Reserve"):!Embodied?TEXT(" · Unavailable"):Selected?TEXT(" · Selected"):TEXT("");
        const bool bPersonal=Ally && (Unit.UnitEntityId==Source->UnitEntityId ||
            Unit.UnitEntityId==Session->BoundRulerId || Session->OwnedRoster.ContainsByPredicate([&](const auto& Entry)
            {
                return Entry.IdentityId==Unit.IdentityId && Entry.Manifestations.ContainsByPredicate(
                    [&](const auto& Copy){return Copy.ManifestationId==Unit.UnitEntityId;});
            }));
        FString HpLine=bPersonal
            ?FString::Printf(TEXT("HP %s / %s"),
                *FOGUiNumberFormatter::Format(Unit.CurrentHp, true, true), *FOGUiNumberFormatter::Format(Unit.Stats.MaxHp, true, true))
            :TEXT("HP Unknown");
        // Selection is not discovery, and even an ally need not be owned.
        const auto* Observed=Body->ObservedTargetForHud(State.BattleId,Unit.UnitEntityId);
        if (!bPersonal && Observed) HpLine=TEXT("HP ")+FOGUiNumberFormatter::CombatHpText(Observed->HpDisplay);
        FString StatusLabel;
        if (Unit.Presence==EOGCombatPresence::Active && !bShowingRulerCommands &&
            !bPerformingAuthoredStrike && !bRulerCommandInProgress)
        {
            if (bPersonal && (!Unit.NativeEffects.IsEmpty() || !Unit.BattleResources.IsEmpty()))
            {
                StatusLabel=TEXT("Status");
                if (!Unit.NativeEffects.IsEmpty())
                {
                    const auto& First=Unit.NativeEffects[0];
                    StatusLabel+=FString::Printf(TEXT("\n×%d"),First.Stacks);
                    if (WorldMode && First.ExpiresAtWorldMilliseconds>=0)
                        StatusLabel+=FString::Printf(TEXT(" · %.1fs"),
                            FMath::Max<int64>(0,First.ExpiresAtWorldMilliseconds-State.WorldElapsedMilliseconds)/1000.);
                    if ((!WorldMode && First.RemainingActions>=0) ||
                        (WorldMode && First.ExpiresAtWorldMilliseconds<0 && First.RemainingActions>0))
                        StatusLabel+=FString::Printf(TEXT(" · %lldA"),static_cast<long long>(First.RemainingActions));
                    if (Unit.NativeEffects.Num()>1) StatusLabel+=FString::Printf(TEXT(" +%d"),Unit.NativeEffects.Num()-1);
                }
            }
            else if (Observed && (!Observed->StatusEffects.IsEmpty() ||
                Observed->Phase.bExactValueVisible || Observed->ResourceState.bExactValueVisible))
            {
                StatusLabel=TEXT("Inspect");
                if (!Observed->StatusEffects.IsEmpty())
                {
                    StatusLabel+=TEXT("\n")+FOGNativeTargetObservation::Timing(Observed->StatusEffects[0]);
                    if (Observed->StatusEffects.Num()>1) StatusLabel+=FString::Printf(TEXT(" +%d"),Observed->StatusEffects.Num()-1);
                }
            }
        }
        // Targetability is not turn eligibility: a living incapacitated or
        // stunned opponent is still a valid target for an authored ability.
        // The canonical action validator determines actual ability targets.
        const FString Name=Ally?OwnedCombatantName(Unit,*Session):FString::Printf(TEXT("Opponent %d"),I+1);
        FString Context=Side+Suffix;
        if (!WorldMode && bPersonal && Unit.CanAct())
        {
            const FString Next=ReadImmediateSuccessor(State,Unit,*Session);
            if (!Next.IsEmpty()) Context+=TEXT("\nNext · ")+Next;
        }
        // Never infer an enemy health percentage from the privileged battle state.
        TOptional<float> Meter;
        if (bPersonal) Meter=HealthFraction(Unit.CurrentHp,Unit.Stats.MaxHp);
        AddTargetCard(Unit.UnitEntityId,Name,Context,HpLine,I,bShowingRulerCommands?FName(TEXT("ruler_command_target")):NAME_None,
            bShowingRulerCommands?(Unit.IsLivingFieldTarget()||bCommandReserve):
                !DetailsBattle.IsValid()&&Own&&(bDefeatedAlly||(Unit.IsAlive()&&Embodied)),Selected,Meter,StatusLabel);
    }
    const float Available=CommandContentWidth;
    Commands->SetWrapSize(Available);
    const float Width=Available>=264.f?(Available-8.f)*.5f:Available;
    if (bShowingRulerCommands)
    {
        TArray<FOGRulerTurnCommandView> Views;
        if (!Core->ReadRulerTurnCommands(Source->UnitEntityId, RulerCommandFocus, Views, Error))
            Feedback->SetText(FText::FromString(CombatFailure(Error)));
        Heading->SetText(FText::FromString(TEXT("RULER COMMANDS")));
        if (bRulerCommandInProgress)
            Feedback->SetText(FText::FromString(TEXT("The Ruler Command is in progress.")));
        AddButton(Commands, TEXT("Return to battle actions"), FString(), TEXT("ruler_commands_toggle"),
            INDEX_NONE, true, false, Width);
        for (int32 Slot = 0; Slot < State.RulerCommandSlots.Num(); ++Slot)
        {
            const auto* Offer = Views.FindByPredicate([&](const auto& Row) { return Row.Id == State.RulerCommandSlots[Slot]; });
            const FString Label = Offer ? Offer->Name : FString(TEXT("Empty command slot"));
            const FString Reason=Offer&&!Offer->Reason.IsEmpty()?CombatFailure(Offer->Reason):FString();
            AddButton(Commands, Label+(Reason.IsEmpty()?FString():TEXT("\n")+Reason),
                Reason, TEXT("ruler_command_issue"), Slot,
                Offer && Offer->bAvailable && !bPerformingAuthoredStrike && !StagedIntent && !bRulerCommandInProgress, false, Width);
        }
        return;
    }
    const bool bDetails=DetailsBattle.IsValid();
    if (bDetails)
    {
        AddButton(Commands,TEXT("Back to actions"),TEXT("Return without using an ability."),
            TEXT("screen_ability_close"),INDEX_NONE,true,true,Available);
        if (!Core->IsNativeEncounterAwaitingWorldRebind())
            Feedback->SetText(FText::FromString(WorldMode || Core->IsPlayerTurnAutoEnabled()?
                TEXT("Read only · combat continues."):TEXT("Read only · return to actions to use an ability.")));
    }
    const auto& Selected=SelectedFocus;
    const auto* WorldRunner=WorldMode?ActualSourceBody->FindComponentByClass<UOGWorldAbilityExecutionComponent>():nullptr;
    const auto* Movement=WorldMode?ActualSourceBody->FindComponentByClass<UOGWorldActionRuntimeComponent>():nullptr;
    // BuildAction deliberately leaves the execution ID empty. The World
    // validator requires a well-formed ID even for a read-only proposal, so
    // use a local probe only. Never stamp it on a control or a real command.
    // BeginNativeAction still allocates the independent live cast identity.
    const FOGEntityId WorldProbe=WorldMode && Own?FOGEntityId::NewId():FOGEntityId();
    for (const auto& Command:Set.Commands)
    {
        FOGResolvedCombatAction Proposal,Expanded; Command.BuildAction(*Source,Selected,Proposal);
        FString Reason; bool Enabled=false;
        const bool bReplacement=WorldMode && HeldCast.IsValid();
        if (WorldMode)
        {
            const auto* Timing=Battle->FindWorldAbility(*Source,Command.SkillId);
            Proposal.ActionId=WorldProbe;
            if (bReplacement)
            {
                // A live cast is not a normal ready action. Only offer to
                // REQUEST an interruption inside the actual cancel window.
                // BeginNativeAction still needs a successful rollback-only
                // replacement preview before it may cancel the held cast.
                const auto Destination=Source->SkillSet.IsUltimate(Command.SkillId)?
                    EOGActionCancelDestination::Ultimate:EOGActionCancelDestination::Skill;
                TArray<FOGEntityId> GuidanceTargets;
                const auto* Rule=Battle->ReadNativeAbilityDefinition(*Source,Command.SkillId);
                const bool bNeedsFocus=Rule && (Rule->Targets==EOGNativeAbilityTargets::SingleAlly ||
                    Rule->Targets==EOGNativeAbilityTargets::SingleEnemy);
                Enabled=Own && Timing && WorldRunner && WorldRunner->GetActiveCastId()==HeldCast &&
                    Movement && Movement->HasActiveAction() && Movement->CanCancelTo(Destination) &&
                    (!bNeedsFocus || !Proposal.TargetUnitIds.IsEmpty()) &&
                    Timing->ReadGuidanceTargets(Proposal.TargetUnitIds,GuidanceTargets,Reason);
            }
            else Enabled=Own && Timing && WorldRunner && Battle->CanBeginWorldAbility(Proposal,Reason);
            Expanded=Proposal;
            if (!Timing) Reason=TEXT("This ability is unavailable here.");
            else if (!Enabled && Reason.IsEmpty()) Reason=TEXT("Current action or cooldown is active.");
            const int64 Cooldown=Battle->GetWorldAbilityReadyAt(Source->UnitEntityId,Command.SkillId)-State.WorldElapsedMilliseconds;
            if (Cooldown>0)
            {
                Enabled=false;
                Reason=Cooldown<100?FString(TEXT("Ready in under 0.1 s")):
                    FString::Printf(TEXT("Ready in %.1f s"),Cooldown/1000.0);
            }
        }
        else Enabled=Own && Battle->ValidateResolvedAction(Proposal,Expanded,Reason);
        // Keep internal validator diagnostics out of the action surface. Specific
        // observable cooldown, targeting and availability guidance follows below.
        if (!Enabled && !Reason.IsEmpty() && !Reason.StartsWith(TEXT("Ready in ")) &&
            Reason!=TEXT("This ability is unavailable here.") && Reason!=TEXT("Current action or cooldown is active."))
            Reason=CombatFailure(Reason);
        // An eligible defeated ally is a real canonical participant without
        // a living World actor. The approved revival executor validates its
        // soul/defeat window. Do not disable actual revival simply because
        // there is deliberately no active skeletal body to click.
        if (Enabled)
            for (const auto& Id:Expanded.TargetUnitIds)
            {
                const FOGCombatUnitState* Target =
                    State.Units.FindByPredicate(
                        [&Id](const FOGCombatUnitState& Unit)
                        { return Unit.UnitEntityId==Id; });
                const bool bDefeatedAlly =
                    Target && Target->Presence==EOGCombatPresence::Defeated &&
                    !Target->IsAlive() && Target->TeamIndex==Source->TeamIndex;
                if (!bDefeatedAlly && !Bodies.Contains(Id))
                {
                    Enabled=false;
                    Reason=TEXT("The selected character is not available on the battlefield.");
                    break;
                }
            }
        // Turn commands execute only when their exact original motion is playable.
        // The same shared controller is used by StageActualTurnAction at commit;
        // do not offer a touch action that cannot reach its authored contact.
        if (!WorldMode && Own && Enabled)
        {
            const UOGCharacterAppearanceComponent* Appearance =
                ActualSourceBody->FindComponentByClass<UOGCharacterAppearanceComponent>();
            const UOGSharedMotionControllerComponent* Motion = Appearance
                ? Appearance->GetMotionController() : nullptr;
            if (!Motion)
                Motion=ActualSourceBody->FindComponentByClass<UOGSharedMotionControllerComponent>();
            const FName ExactMotion=FOGNativeBattleCommands::MotionForResolvedAction(
                *Source,Expanded,Battle->ResolveNativeAbilityMotion(*Source,Expanded.SkillId));
            if (!Motion || ExactMotion.IsNone() ||
                !Motion->CanResolveTurnContactAction(ExactMotion))
            {
                Enabled=false;
                Reason=TEXT("This ability needs compatible character motion.");
            }
        }
        if (!Own) Reason=bPerformingAuthoredStrike?TEXT("Your current action is still in progress."):
            WorldMode?TEXT("Unavailable right now."):TEXT("Wait for this character’s turn.");
        const auto* Ability=Battle->ReadNativeAbilityDefinition(*Source,Command.SkillId);
        if (Own && !Enabled && Selected.IsEmpty() && !Command.bSelfTarget && Ability &&
            (Ability->Targets==EOGNativeAbilityTargets::SingleEnemy || Ability->Targets==EOGNativeAbilityTargets::SingleAlly) &&
            !Reason.StartsWith(TEXT("Ready in ")))
            Reason=Ability->Targets==EOGNativeAbilityTargets::SingleEnemy?
                TEXT("Choose an opponent."):TEXT("Choose an ally.");
        if (!Enabled && Reason.IsEmpty()) Reason=TEXT("Unavailable right now.");
        FString CommandName=BattleSkillCopy(Command,Command.Label);
        if (CommandName.IsEmpty())
            CommandName=UOGNativeUiContentDefinition::LabelOr(TEXT("ability"),Command.SkillId,
                FText::FromString(Command.bFantasm?TEXT("Fantasm"):TEXT("Ability"))).ToString();
        FString Hint=BattleSkillCopy(Command,Command.Hint);
        if (bDetails)
        {
            if (Hint.IsEmpty())
            {
                FOGNativeUiLabel Label;
                if (UOGNativeUiContentDefinition::FindLabel(TEXT("ability"),Command.SkillId,Label))
                    Hint=BattleSkillCopy(Command,Label.Description.ToString());
            }
            AddAbilityReadout(CommandName,BattleCommandFacts(*Battle,*Source,Command,Hint),
                Enabled?(bReplacement?FString(TEXT("Interruption may be requested. The new action must be accepted.")):
                    FString(TEXT("Available for this selection"))):Reason,Available);
            continue;
        }
        const FString Label=CommandName+(Own && !Enabled?TEXT("\n")+Reason:
            bReplacement && Enabled?FString(TEXT("\nTry instead · interrupts current action")):FString());
        auto* Control=AddButton(Commands,Label,Enabled?Hint:Reason,Command.Id,INDEX_NONE,Enabled,false,Width,&Command);
        Control->PresentedSkill=Command.SkillId;
        Control->PresentedBranch=Command.Branch;
        Control->PresentedMode=Command.Mode;
        Control->PresentedAction.Reset();
        if (Enabled)
        {
            auto View=MakeShared<FOGPlayerBattleChoiceReview>();
            View->Battle=State.BattleId; View->Source=Controlled; View->SourceBody=ActualSourceBody;
            View->Version=Source->SkillSet.CurrentForm; View->Skill=Command.SkillId;
            View->Command=Command.Id; View->Branch=Command.Branch; View->Mode=Command.Mode;
            View->Revision=Battle->GetNativeAbilityRevision(); View->TurnSequence=Control->PresentedTurnSequence;
            View->bWorld=WorldMode; View->Cast=HeldCast;
            View->Choice=Proposal.ResolutionJson; View->Targets=Proposal.TargetUnitIds;
            for (const auto& Id:View->Targets)
            {
                const auto* Recipient=State.Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Id;});
                if (!Recipient) break;
                View->TargetVersions.Add(Recipient->SkillSet.CurrentForm);
            }
            if (View->TargetVersions.Num()==View->Targets.Num()) Control->PresentedAction=View;
            else Control->SetIsEnabled(false);
        }
    }
    if (Set.Commands.IsEmpty())
        AddAbilityReadout(TEXT("No available abilities"),TEXT("Check this character’s equipped skills."),FString(),Available);
    if (bDetails) return;
    if (!Set.Commands.IsEmpty())
        AddButton(Commands,TEXT("Ability details"),TEXT("Read effects, costs and timing without acting."),
            TEXT("screen_ability_open"),INDEX_NONE,true,false,Width);
    // v0.36 AH.8: World/Turn hybrid phases are encounter-owned mechanics,
    // never an unrestricted player button. The boss phase controller/actual
    // authoritative battle transition is responsible for changing modes.
    // Current UMG reflects the canonical execution mode without changing it.
    if (!WorldMode)
    {
        AddButton(Commands,Core->IsPlayerTurnAutoEnabled()?TEXT("Auto: On"):TEXT("Auto: Off"),
            TEXT("Use Auto for your turns. A manual action turns Auto off."),
            TEXT("screen_auto"),INDEX_NONE,true,Core->IsPlayerTurnAutoEnabled(),Width);
        AddButton(Commands, FString::Printf(TEXT("Speed · %d×"), Core->GetPlayerTurnTactics().PlaybackRate),
            TEXT("Cycle turn presentation speed."), TEXT("screen_speed"), INDEX_NONE, true, false, Width);
        AddButton(Commands, TEXT("Cinematics · ") + Body->GetCinematicPolicyLabel(),
            TEXT("Change Ultimate camera presentation."), TEXT("screen_cinematics"), INDEX_NONE, true, false, Width);
        AddButton(Commands,TEXT("Tactics"),TEXT("Edit Auto priorities for compatible characters."),
            TEXT("screen_tactics"),INDEX_NONE,true,false,Width);
        AddButton(Commands, TEXT("Formation"), TEXT("Pause turn decisions and inspect your reserves."),
            TEXT("formation_open"), INDEX_NONE, !bPerformingAuthoredStrike && !StagedIntent, false, Width);
        if (State.RulerCommandSlots.ContainsByPredicate([](const auto& Id) { return Id.IsValid(); }))
            AddButton(Commands, TEXT("Ruler Commands"), TEXT("Show the commands prepared for this encounter."),
                TEXT("ruler_commands_toggle"), INDEX_NONE, true, false, Width);
    }
    AddButton(Commands,TEXT("Pause"),TEXT("Open the existing pause controls."),TEXT("screen_pause"),INDEX_NONE,true,false,Width);
    AddButton(Commands,TEXT("Settings"),TEXT("Open the existing game settings."),TEXT("screen_settings"),INDEX_NONE,true,false,Width);
    AddButton(Commands,TEXT("Ruler"),TEXT("Return to the existing Ruler interface."),TEXT("screen_ruler"),INDEX_NONE,true,false,Width);
}

void UOGNativeBattleWidget::RefreshTurnTimeline(const FOGTurnBattle& Battle,
    const UOGGate12RulerSessionSubsystem& Session, const FOGCombatUnitState& Source, int32 Rate)
{
    if (!Timeline || !TimelineFrame) return;

    const auto& State = Battle.GetState();
    TArray<FOGTurnTimelineEntryViewModel> Insertions;
    for (const FOGQueuedTriggeredAction& Queued : Battle.GetPendingTriggeredActions())
    {
        FOGTurnTimelineEntryViewModel& Entry = Insertions.AddDefaulted_GetRef();
        Entry.EntityId = Queued.OwnerUnitId;
        Entry.ActionValue = State.CurrentActionValue;
        Entry.Marker = TEXT("interrupt");
    }
    FOGTurnBattlePresentationViewModel View;
    FString Error;
    if (!FOGUiViewModelService::BuildTurnBattlePresentation(State, static_cast<float>(Rate),
        Character->GetCinematicRepeatPolicy() != TEXT("never"), Insertions, {}, View, Error))
    {
        TimelineFrame->SetVisibility(ESlateVisibility::Collapsed);
        return;
    }

    TMap<FOGEntityId, FOGCombatTimelineChange> RecentChanges;
    TArray<FOGEntityId> ResolvedInterrupts;
    const auto& Events = Battle.GetLog().GetEvents();
    for (int32 Index = Events.Num() - 1; Index >= 0; --Index)
    {
        const FOGCombatLogEvent& Event = Events[Index];
        if (Event.Type == EOGCombatLogEventType::ActionResolved)
        {
            for (const FOGCombatTimelineChange& Change : Event.TimelineChanges)
                if (!RecentChanges.Contains(Change.ActorId)) RecentChanges.Add(Change.ActorId, Change);
            if (Event.bInterrupt) ResolvedInterrupts.AddUnique(Event.SourceUnitId);
        }
        if (Event.Type == EOGCombatLogEventType::ActionDeclared && !Event.bInterrupt) break;
    }

    auto LabelFor = [&](const FOGEntityId& Id)
    {
        const int32 Index = State.Units.IndexOfByPredicate([&](const auto& Unit) { return Unit.UnitEntityId == Id; });
        if (Index == INDEX_NONE) return FString(TEXT("Combatant"));
        const FOGCombatUnitState& Unit = State.Units[Index];
        if (Unit.UnitEntityId == Session.BoundRulerId) return FString(TEXT("Ruler"));
        if (Unit.TeamIndex == Source.TeamIndex)
        {
            const FString Name=OwnedCombatantName(Unit,Session);
            if (Name!=TEXT("Ally")) return Name;
        }
        return FString::Printf(TEXT("%s %d"), Unit.TeamIndex == Source.TeamIndex ? TEXT("Ally") : TEXT("Opponent"), Index + 1);
    };
    auto AddEntry = [&](const FString& Label, const FLinearColor& Color)
    {
        auto* Text = WidgetTree->ConstructWidget<UTextBlock>();
        Text->SetFont(BattleFont(15));
        Text->SetText(FText::FromString(Label));
        Text->SetColorAndOpacity(Color);
        Text->SetMargin(FMargin(4, 2, 20, 2));
        Timeline->AddChild(Text);
    };

    const float Scroll = Timeline->GetScrollOffset();
    Timeline->ClearChildren();
    const int32 Acting = Battle.SelectNextActingUnitIndex();
    for (const auto& Entry : View.Timeline)
    {
        const FString Name = LabelFor(Entry.EntityId);
        if (Entry.Marker == TEXT("interrupt"))
        {
            AddEntry(TEXT("Interrupt · ") + Name, Gold);
            continue;
        }
        const bool bNext = State.Units.IsValidIndex(Acting) && State.Units[Acting].UnitEntityId == Entry.EntityId;
        FString Text = bNext ? TEXT("Now · ") + Name : FString::Printf(TEXT("%s · AV %lld"), *Name,
            static_cast<long long>(FMath::Max<int64>(0, Entry.ActionValue - State.CurrentActionValue)));
        if (const auto* Change = RecentChanges.Find(Entry.EntityId))
            Text += FString::Printf(TEXT(" · %s %lld"),
                Change->After < Change->Before ? TEXT("Advance") : TEXT("Delay"),
                static_cast<long long>(FMath::Abs(Change->After - Change->Before)));
        AddEntry(Text, bNext ? Gold : Pale);
    }
    for (const FOGEntityId& Id : ResolvedInterrupts)
        AddEntry(TEXT("Interrupt resolved · ") + LabelFor(Id), Gold);

    Timeline->SetScrollOffset(Scroll);
    TimelineFrame->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
}

void UOGNativeBattleWidget::ActivatePresented(const UOGNativeBattleButton& Button)
{
    if (const auto* PC=GetOwningPlayer())
        if (const auto* Hud=Cast<AOGWorldPresentationHud>(PC->GetHUD()); Hud && Hud->HasTargetInspection()) return;
    if (!Character.IsValid() || !IsVisible() || Button.PresentedSignature!=Signature ||
        !LiveButtons.ContainsByPredicate([&](const auto& Entry){return Entry.Get()==&Button;})) return;
    const auto* Game=GetGameInstance();
    const auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle) return;
    const auto& State=Battle->GetState();
    const auto Reject=[&]()
    {
        LastActionMessage=TEXT("The encounter has changed. Choose the action again.");
        Signature.Reset(); Refresh();
    };
    if (State.BattleId!=Button.PresentedBattle ||
        static_cast<uint8>(State.ExecutionMode)!=Button.PresentedExecutionMode ||
        static_cast<uint8>(State.Status)!=Button.PresentedStatus) { Reject(); return; }
    if (State.Status==EOGTurnBattleStatus::Completed &&
        (State.BattleId!=PresentedResultBattle || !PresentedResultReceipt.IsValid() ||
        Core->GetLastNativeBattleOutcome().CompletionEventId!=PresentedResultReceipt ||
        Core->GetLastNativeBattleOutcome().BattleId!=PresentedResultBattle)) { Reject(); return; }
    if (bEditingTactics && Button.Command.ToString().StartsWith(TEXT("tactics_")) &&
        (Battle->GetLog().GetNextSequence()!=Button.PresentedTurnSequence || !HasCurrentTacticalView(*Core,*Battle)))
    { Reject(); return; }
    if (Button.PresentedParty)
    {
        InvokeWorldParty(Button);
        return;
    }
    if (!Button.PresentedSkill.IsValid() && Button.Command==TEXT("screen_ability_close"))
    {
        if (CloseAbilityDetails()) Refresh();
        return;
    }
    const bool bOpenDetails=!Button.PresentedSkill.IsValid() && Button.Command==TEXT("screen_ability_open");
    const bool bInspect=Button.Command==TEXT("observe_target");
    if (DetailsBattle.IsValid() && !bInspect) return;
    const bool bTarget=Button.Command.IsNone() || Button.Command==TEXT("ruler_command_target") ||
        Button.Command==TEXT("formation_unit") || bInspect;
    if (bTarget && (!State.Units.IsValidIndex(Button.TargetIndex) ||
        State.Units[Button.TargetIndex].UnitEntityId!=Button.PresentedTarget)) { Reject(); return; }
    const bool bRulerIssue=Button.Command==TEXT("ruler_command_issue");
    if (bRulerIssue && (!State.RulerCommandSlots.IsValidIndex(Button.TargetIndex) ||
        State.RulerCommandSlots[Button.TargetIndex]!=Button.PresentedRulerCommand ||
        RulerCommandFocus!=Button.PresentedTarget)) { Reject(); return; }
    if (Button.PresentedSkill.IsValid() || bRulerIssue || bOpenDetails ||
        (bTarget && Button.Command!=TEXT("formation_unit")))
    {
        FOGEntityId Source; AActor* Actual=nullptr; FString Error;
        if (!Character->ReadPlayerBattleCommandSource(Source,Actual,Error) ||
            Source!=Button.PresentedSource || !IsValid(Actual) ||
            (State.ExecutionMode==EOGCombatExecutionMode::Turn &&
             Battle->GetLog().GetNextSequence()!=Button.PresentedTurnSequence)) { Reject(); return; }
        if (bOpenDetails || Button.PresentedSkill.IsValid())
        {
            const auto* Unit=State.Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Source;});
            if (!Unit || Button.PresentedKitRevision!=Battle->GetNativeAbilityRevision() ||
                Unit->SkillSet.CurrentForm!=Button.PresentedVersion) { Reject(); return; }
        }
        if (bOpenDetails)
        {
            if (bEditingTactics || bShowingRulerCommands || InspectedBattle.IsValid() ||
                State.Status!=EOGTurnBattleStatus::Running || DetailsBattle.IsValid())
            { Reject(); return; }
            DetailsBattle=State.BattleId; DetailsUnit=Source; DetailsVersion=Button.PresentedVersion;
            bDetailsWorld=State.ExecutionMode==EOGCombatExecutionMode::World;
            PreDetailsOffset=ActionScroll->GetScrollOffset();
            ActionScroll->SetScrollOffset(0.f); Signature.Reset(); Refresh();
            return;
        }
        if (Button.PresentedSkill.IsValid())
        {
            FOGNativeBattleCommandSet Current;
            if (ReadSelection()!=Button.PresentedSelection ||
                !Character->ReadOwnedLuminousBattleCommands(Current,Error) ||
                !Current.Commands.ContainsByPredicate([&](const auto& Row)
                {
                    return Row.Id==Button.Command && Row.SkillId==Button.PresentedSkill &&
                        Row.Branch==Button.PresentedBranch && Row.Mode==Button.PresentedMode;
                })) { Reject(); return; }
            // Retain the immutable presentation across callbacks. The
            // command owner reconstructs and checks the current request
            // after synchronization and again inside the World start.
            const auto Reviewed=Button.PresentedAction;
            if (!Reviewed || Reviewed->Cast!=(Reviewed->bWorld?Battle->GetUnitWorldCast(Source):FOGEntityId()) ||
                Reviewed->SourceBody.Get()!=Actual) { Reject(); return; }
            const bool bAccepted=Character->SubmitPresentedBattleCommand(Reviewed->Command,Error,Reviewed.Get());
            LastActionMessage=bAccepted?FString():CombatFailure(Error);
            Signature.Reset(); Refresh(); return;
        }
    }
    if (bInspect)
    {
        auto* PC=GetOwningPlayer();
        auto* Hud=PC?Cast<AOGWorldPresentationHud>(PC->GetHUD()):nullptr;
        if (!Hud || bEditingTactics || bShowingRulerCommands || InspectedBattle.IsValid() ||
            !Character.IsValid() || Character->TargetObservationRevisionForHud()!=Button.PresentedObservationRevision ||
            Battle->GetLog().GetNextSequence()!=Button.PresentedTurnSequence ||
            !Hud->ShowTargetInspection(*Character.Get(),State.BattleId,Button.PresentedTarget)) Reject();
        return;
    }
    Activate(Button.Command,Button.TargetIndex);
}

void UOGNativeBattleWidget::Activate(FName Command,int32 TargetIndex)
{
    if (!Character.IsValid()) return;
    if (Command.ToString().StartsWith(TEXT("formation_")))
    {
        ActivateFormationInspection(Command, TargetIndex);
        Signature.Reset();
        Refresh();
        return;
    }
    if (InspectedBattle.IsValid()) return;
    if (Command == TEXT("ruler_commands_toggle") || Command == TEXT("ruler_command_target") ||
        Command == TEXT("ruler_command_issue"))
    {
        auto* Core = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
        const auto* Battle = Core ? Core->GetOwnedLuminousTurnBattle() : nullptr;
        if (!Battle || Battle->GetState().Status != EOGTurnBattleStatus::Running ||
            Battle->GetState().ExecutionMode != EOGCombatExecutionMode::Turn || Battle->GetState().RulerCommandSlots.IsEmpty()) return;
        const auto& State = Battle->GetState();
        if (Command == TEXT("ruler_commands_toggle"))
        {
            bShowingRulerCommands = !bShowingRulerCommands;
            bEditingTactics = false;
            RulerCommandFocus = FOGEntityId();
            RulerCommandBattle = State.BattleId;
            LastActionMessage.Reset();
            ActionScroll->SetScrollOffset(0.f);
        }
        else if (bShowingRulerCommands && RulerCommandBattle == State.BattleId && Character->IsFoundationWorldInputAllowed())
        {
            if (Command == TEXT("ruler_command_target") && State.Units.IsValidIndex(TargetIndex) &&
                State.Units[TargetIndex].IsAlive() && State.Units[TargetIndex].Presence != EOGCombatPresence::Removed)
            {
                RulerCommandFocus = State.Units[TargetIndex].UnitEntityId;
                LastActionMessage.Reset();
            }
            else if (Command == TEXT("ruler_command_issue") && State.RulerCommandSlots.IsValidIndex(TargetIndex))
            {
                const FOGContentId Id = State.RulerCommandSlots[TargetIndex];
                FOGEntityId Controlled;
                AActor* Source = nullptr;
                FString Error;
                if (Id.IsValid() && Character->ReadPlayerBattleCommandSource(Controlled, Source, Error) &&
                    !Core->SubmitRulerTurnCommand(Controlled, RulerCommandFocus, Id, Error) && Error.IsEmpty())
                    Error = TEXT("This Ruler Command could not be issued.");
                LastActionMessage = CombatFailure(Error);
            }
        }
        Signature.Reset();
        Refresh();
        return;
    }
    if (bShowingRulerCommands) return;
    if (Command==TEXT("screen_tactics"))
    {
        auto* Game=Character->GetGameInstance();
        auto* Core=Game ? Game->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
        const auto* Battle=Core ? Core->GetOwnedLuminousTurnBattle() : nullptr;
        if (!Battle || Battle->GetState().Status!=EOGTurnBattleStatus::Running ||
            Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::Turn) return;
        Core->SetPlayerTurnAutoEnabled(false);
        bEditingTactics=!bEditingTactics;
        ResetTacticsEditor();
        SetIsFocusable(bEditingTactics);
        ActionScroll->SetScrollOffset(0);
        LastActionMessage.Reset();
        Signature.Reset(); Refresh();
        if (bEditingTactics) SetKeyboardFocus();
        else UWidgetBlueprintLibrary::SetFocusToGameViewport();
        return;
    }
    if (bEditingTactics && Command!=TEXT("screen_settings") && Command!=TEXT("screen_auto") && Command!=TEXT("screen_pause"))
    {
        const ETacticsPage Previous=TacticsPage;
        EditTurnTactics(Command,TargetIndex);
        if (Previous!=TacticsPage) ActionScroll->SetScrollOffset(0);
        Signature.Reset(); Refresh();
        if (bEditingTactics) SetKeyboardFocus();
        return;
    }
    if (Command == TEXT("screen_cinematics"))
    {
        Character->CycleCinematicRepeatPolicy();
        Signature.Reset();
        Refresh();
        return;
    }
    if (Command == TEXT("screen_speed"))
    {
        auto* Game = Character->GetGameInstance();
        const auto* Core = Game ? Game->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
        if (!Core) return;
        const auto& Displayed = Core->GetPlayerTurnTactics();
        auto Replacement = Displayed;
        Replacement.PlaybackRate = Displayed.PlaybackRate % 3 + 1;
        if (FOGPlayerTurnTactics::Save(Displayed, Replacement, LastActionMessage))
            LastActionMessage.Reset();
        else LastActionMessage=CombatFailure(LastActionMessage);
        Signature.Reset();
        Refresh();
        return;
    }
    if (Command==TEXT("screen_results_history"))
    {
        auto* Player=Cast<APlayerController>(Character->GetController());
        auto* Hud=Player?Cast<AOGWorldPresentationHud>(Player->GetHUD()):nullptr;
        auto* Game=GetGameInstance();
        auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
        const auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
        if (!Hud || !Session || !Battle || Battle->GetState().Status!=EOGTurnBattleStatus::Completed) return;
        const auto BattleId=Battle->GetState().BattleId;
        FString Error;
        if (!Session->Navigate(EOGRulerPrimaryDestination::Records,Error) || !Hud->ShowNativeRulerSurface(Error))
        {
            LastActionMessage=CombatFailure(Error); Signature.Reset(); Refresh(); return;
        }
        Hud->OpenPlayerHistory(true,BattleId);
        return;
    }
    if (Command==TEXT("screen_results_close"))
    {
        const auto* Game=Character->GetGameInstance(); const auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
        if (!Battle || Battle->GetState().Status!=EOGTurnBattleStatus::Completed ||
            Battle->GetState().BattleId!=PresentedResultBattle || !PresentedResultReceipt.IsValid() ||
            Core->GetLastNativeBattleOutcome().CompletionEventId!=PresentedResultReceipt ||
            Core->GetLastNativeBattleOutcome().BattleId!=PresentedResultBattle)
        { Signature.Reset(); Refresh(); return; }
        DismissedResultReceipt=PresentedResultReceipt;
        // Release the real World's touch/camera input from the completed
        // combat overlay. A dismissed native UMG result cannot keep the
        // player stuck in GameAndUI mode during ordinary exploration.
        SetVisibility(ESlateVisibility::Collapsed);
        if (APlayerController* Player=Cast<APlayerController>(Character->GetController()))
        {
            Player->SetInputMode(FInputModeGameOnly());
            Player->bShowMouseCursor=false;
            Character->RefreshFoundationInputState();
        }
        return;
    }
    if (Command==TEXT("screen_combat_mode"))
    {
        // Retired the former generic mode-switch interaction. Old delayed
        // input/focus receipts must not bypass encounter-authored boss phases.
        LastActionMessage=TEXT("Combat phases follow the current encounter mechanics.");
        Signature.Reset();
        Refresh();
        return;
    }
    if (Command==TEXT("screen_auto"))
    {
        FOGEntityId Local; FString Error;
        if (auto* Game=Character->GetGameInstance())
            if (auto* Core=Game->GetSubsystem<UOGGameCoreSubsystem>())
            {
                // A failed streamed-body rebind must never trap the player
                // in Auto. Turning it ON still requires real local authority.
                if (Core->IsPlayerTurnAutoEnabled()) Core->SetPlayerTurnAutoEnabled(false);
                else if (Character->ReadControlledCanonicalBattleUnit(Local,Error))
                    Core->SetPlayerTurnAutoEnabled(true);
            }
        Signature.Reset(); Refresh(); return;
    }
    if (Command==TEXT("screen_pause")) { Character->SetFoundationPauseMenuOpen(true); return; }
    if (Command==TEXT("screen_settings")) { Character->SetFoundationSettingsOpen(true); return; }
    if (Command==TEXT("screen_ruler"))
    {
        if (auto* Player=Cast<APlayerController>(Character->GetController()))
            if (auto* Hud=Cast<AOGWorldPresentationHud>(Player->GetHUD())) Hud->NotifyHitBoxClick(TEXT("OG.World.Ruler"));
        return;
    }
    // The action route above always requires a reviewed command. Never
    // reinterpret an unrecognized menu action as a kit action or target.
    if (!Command.IsNone() || TargetIndex==INDEX_NONE) return;
    FString Error;
    const bool Accepted=Character->SelectOwnedLuminousBattleTarget(TargetIndex,Error);
    LastActionMessage=Accepted?FString():CombatFailure(Error);
    Signature.Reset(); Refresh();
}
void UOGNativeBattleWidget::NativeTick(const FGeometry& Geometry,float DeltaSeconds)
{
    Super::NativeTick(Geometry,DeltaSeconds);
    const auto Size=BattleCanvas?BattleCanvas->GetCachedGeometry().GetLocalSize():Geometry.GetLocalSize();
    const bool bMeasured=Size.X>1.f && Size.Y>1.f && FMath::IsFinite(Size.X) && FMath::IsFinite(Size.Y);
    const bool bChanged=bMeasured && (FMath::Abs(Size.X-ViewWidth)>=.5f || FMath::Abs(Size.Y-ViewHeight)>=.5f);
    const bool bMirror=(AppliedSurface==EBattleSurface::World || AppliedSurface==EBattleSurface::Turn) &&
        Character.IsValid() && Character->GetLeftHandedControls();
    RefreshElapsed+=DeltaSeconds;
    if (RefreshElapsed>=.2f || bChanged || bMirror!=bAppliedMirror)
    {
        // Do not destroy a native button underneath a player's held touch.
        // On release ActivatePresented still validates the live battle,
        // command, source, target and turn sequence before dispatch.
        LiveButtons.RemoveAll([](const auto& Button){return !Button.IsValid();});
        if (!LiveButtons.ContainsByPredicate([&](const auto& Button)
            { return Button.IsValid() && Button->PresentedSignature==Signature && Button->IsPressed(); }))
        {
            if (bMirror!=bAppliedMirror) Signature.Reset();
            if (bChanged)
            {
                ViewWidth=static_cast<float>(Size.X); ViewHeight=static_cast<float>(Size.Y);
                Signature.Reset();
            }
            RefreshElapsed=0; Refresh();
        }
    }
}
