#include "UI/OGNativeBattleWidget.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGUiViewModelService.h"
#include "UI/OGNativeUiContent.h"
#include "UI/OGNativeCombatHistoryWidget.h"
#include "Misc/ScopeExit.h"

#include "World/OGStartingRegionPresentation.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGCombatIntentKnowledge.h"
#include "Persistence/OGWorldStore.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "EngineUtils.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/ProgressBar.h"
#include "Components/ButtonSlot.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/EditableTextBox.h"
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
const TCHAR* TurnPresetLabel(EOGPlayerTurnPreset Preset)
{
    switch (Preset)
    {
    case EOGPlayerTurnPreset::Pressure: return TEXT("Pressure");
    case EOGPlayerTurnPreset::Recovery: return TEXT("Recovery");
    default: return TEXT("Balanced");
    }
}
const TCHAR* TurnFocusLabel(EOGPlayerTurnFocus Focus)
{
    switch (Focus)
    {
    case EOGPlayerTurnFocus::Self: return TEXT("Self");
    case EOGPlayerTurnFocus::Ally: return TEXT("Living ally");
    case EOGPlayerTurnFocus::Opponent: return TEXT("Living opponent");
    case EOGPlayerTurnFocus::DefeatedAlly: return TEXT("Defeated ally");
    default: return TEXT("Any target");
    }
}
int32 CycleTurnHpThreshold(int32 Current)
{
    if (Current > 75) return 75;
    if (Current > 50) return 50;
    if (Current > 25) return 25;
    return 100;
}
const FLinearColor Gold(.82f,.73f,.57f,1);
const FLinearColor Pale(.93f,.91f,.95f,1);
}
void UOGNativeBattleButton::Invoke() { if (Screen && GetIsEnabled()) Screen->ActivatePresented(*this); }
bool UOGNativeBattleWidget::IsForCharacter(const AOGWorldPrototypeCharacter* InCharacter) const { return Character.Get()==InCharacter; }
void UOGNativeBattleWidget::BindCharacter(AOGWorldPrototypeCharacter* InCharacter)
{
    if (Character.Get()==InCharacter) return;
    CloseTurnInspection();
    bShowingRulerCommands = false;
    RulerCommandFocus = RulerCommandBattle = FOGEntityId();
    Character=InCharacter; bEditingTactics=false; Signature.Reset(); LastActionMessage.Reset(); Refresh();
}
void UOGNativeBattleWidget::NativeConstruct()
{
    ON_SCOPE_EXIT { if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this); };

    Super::NativeConstruct();
    if (!WidgetTree || WidgetTree->RootWidget) return;
    auto* Safe=WidgetTree->ConstructWidget<USafeZone>();
    Safe->SetVisibility(ESlateVisibility::SelfHitTestInvisible); WidgetTree->RootWidget=Safe;
    auto* Canvas=WidgetTree->ConstructWidget<UCanvasPanel>(); Safe->AddChild(Canvas);
    Canvas->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    auto Panel=[&](float Top,float Bottom,UCanvasPanelSlot*& Out)
    {
        auto* Frame=WidgetTree->ConstructWidget<UBorder>();
        Frame->SetBrushColor(FLinearColor(.011f,.008f,.024f,.94f));
        Frame->SetPadding(FMargin(16,12)); Frame->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
        Out=Canvas->AddChildToCanvas(FOGNativeUiStyle::Surface(*WidgetTree,Frame)); Out->SetAnchors(FAnchors(.02f,Top,.98f,Bottom));
        Out->SetOffsets(FMargin(0)); return Frame;
    };
    UCanvasPanelSlot* HeaderSlot=nullptr; auto* Header=Panel(.02f,.25f,HeaderSlot); HeaderPanelSlot=HeaderSlot;
    auto* Column=WidgetTree->ConstructWidget<UVerticalBox>(); Header->AddChild(Column);
    Heading=WidgetTree->ConstructWidget<UTextBlock>(); Heading->SetFont(BattleFont(22,true));
    Heading->SetColorAndOpacity(Gold); Heading->SetAutoWrapText(true); Column->AddChildToVerticalBox(Heading);
    Resources=WidgetTree->ConstructWidget<UTextBlock>(); Resources->SetFont(BattleFont(16));
    Resources->SetColorAndOpacity(Pale); Resources->SetAutoWrapText(true);
    Column->AddChildToVerticalBox(Resources)->SetPadding(FMargin(0,4,0,8));
    auto AddMeter=[&](UProgressBar*& Meter,float Height)
    {
        Meter=WidgetTree->ConstructWidget<UProgressBar>();
        Meter->SetVisibility(ESlateVisibility::HitTestInvisible);
        auto* Bounds=WidgetTree->ConstructWidget<USizeBox>();Bounds->SetHeightOverride(Height);Bounds->AddChild(Meter);
        Column->AddChildToVerticalBox(Bounds)->SetPadding(FMargin(0,0,0,5));
    };
    UProgressBar* Health=nullptr;UProgressBar* Ultimate=nullptr;
    AddMeter(Health,5);AddMeter(Ultimate,3);HealthBar=Health;UltimateBar=Ultimate;
    Targets=WidgetTree->ConstructWidget<UScrollBox>(); Targets->SetOrientation(Orient_Horizontal);
    Column->AddChildToVerticalBox(Targets)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    UCanvasPanelSlot* TimelineSlot = nullptr;
    TimelineFrame = Panel(.25f, .34f, TimelineSlot);
    TimelineFrame->SetPadding(FMargin(12, 4));
    TimelineFrame->SetVisibility(ESlateVisibility::Collapsed);
    Timeline = WidgetTree->ConstructWidget<UScrollBox>();
    Timeline->SetOrientation(Orient_Horizontal);
    TimelineFrame->AddChild(Timeline);

    UCanvasPanelSlot* LowerSlot=nullptr; auto* Lower=Panel(.61f,.98f,LowerSlot); ActionPanelSlot=LowerSlot;
    auto* LowerColumn=WidgetTree->ConstructWidget<UVerticalBox>(); Lower->AddChild(LowerColumn);
    Feedback=WidgetTree->ConstructWidget<UTextBlock>(); Feedback->SetFont(BattleFont(16));
    Feedback->SetColorAndOpacity(Gold); Feedback->SetAutoWrapText(true);
    LowerColumn->AddChildToVerticalBox(Feedback)->SetPadding(FMargin(0,0,0,8));
    ActionScroll=WidgetTree->ConstructWidget<UScrollBox>();
    LowerColumn->AddChildToVerticalBox(ActionScroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    Commands=WidgetTree->ConstructWidget<UWrapBox>(); Commands->SetExplicitWrapSize(true);
    Commands->SetInnerSlotPadding(FVector2D(8,8)); ActionScroll->AddChild(Commands);
    Refresh();
}
void UOGNativeBattleWidget::NativeDestruct()
{
    CloseTurnInspection();
    bShowingRulerCommands = false;
    RulerCommandFocus = RulerCommandBattle = FOGEntityId();
    Super::NativeDestruct();
}

TArray<FOGEntityId> UOGNativeBattleWidget::ReadSelection() const
{
    if (!Character.IsValid()) return {};
    TArray<FOGEntityId> Selection=Character->GetSelectedCanonicalTurnTargets();
    if (Selection.IsEmpty() && Character->HasTargetHudProjectionForHud())
        Selection.Add(Character->GetTargetHudProjectionForHud().TargetEntityId);
    return Selection;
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
        Button.Command==TEXT("formation_unit"))
    {
        if (State.Units.IsValidIndex(Button.TargetIndex))
            Button.PresentedTarget=State.Units[Button.TargetIndex].UnitEntityId;
    }
}

UOGNativeBattleButton* UOGNativeBattleWidget::AddButton(UPanelWidget* Parent,const FString& Label,const FString& Hint,
    FName Command,int32 TargetIndex,bool Enabled,bool Selected,float Width)
{
    auto* Bounds=WidgetTree->ConstructWidget<USizeBox>();
    Bounds->SetWidthOverride(Width); Bounds->SetMinDesiredHeight(68);
    Parent->AddChild(Bounds);
    auto* Button=WidgetTree->ConstructWidget<UOGNativeBattleButton>();
    Button->Screen=this; Button->Command=Command; Button->TargetIndex=TargetIndex;
    StampButton(*Button);
    // Native touch, keyboard and gamepad share the same authoritative action.
    Button->SetIsEnabled(Enabled); Button->SetToolTipText(FText::FromString(Hint));
    Button->SetBackgroundColor(Selected?FLinearColor(.26f,.17f,.31f,1):FLinearColor(.07f,.045f,.105f,1));
    Button->OnClicked.AddDynamic(Button,&UOGNativeBattleButton::Invoke);
    FOGNativeUiStyle::SkinButton(*Button);
    Bounds->AddChild(FOGNativeUiStyle::Surface(*WidgetTree,Button,Selected?EOGNativeSurface::PrimaryAction:EOGNativeSurface::Action,Selected));
    auto* Text=WidgetTree->ConstructWidget<UTextBlock>(); Text->SetFont(BattleFont(17));
    Text->SetAutoWrapText(true); Text->SetText(FText::FromString(Label));
    Text->SetColorAndOpacity(Selected?Gold:Enabled?Pale:FLinearColor(.49f,.47f,.53f,1));
    if (auto* NativeButtonSlot=Cast<UButtonSlot>(Button->AddChild(Text)))
    { NativeButtonSlot->SetPadding(FMargin(12,10)); NativeButtonSlot->SetVerticalAlignment(VAlign_Center); }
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
        else if (State.ExecutionMode==EOGCombatExecutionMode::Turn && Effect.RemainingActions>=0)
            Label+=FString::Printf(TEXT(" · %lld actions"),static_cast<long long>(Effect.RemainingActions));
        if (Definition->Mechanic==EOGNativeEffectMechanic::Barrier || Definition->Mechanic==EOGNativeEffectMechanic::OverhealBarrier ||
            Definition->Mechanic==EOGNativeEffectMechanic::OverflowHp)
            Label+=(Definition->Mechanic==EOGNativeEffectMechanic::OverflowHp?TEXT(" · Extra vitality "):TEXT(" · Barrier "))+
                FOGUiNumberFormatter::Format(Effect.BarrierRemaining,true,false);
        Labels.Add(MoveTemp(Label));
    }
    return FString::Join(Labels,TEXT("   •   "));
}
void UOGNativeBattleWidget::ApplyCombatLayout(bool WorldCombat)
{
    bWorldCombatLayout=WorldCombat;
    if (!ActionPanelSlot || !HeaderPanelSlot) return;
    const bool Portrait=ViewWidth<ViewHeight;
    const bool Compact=WorldCombat&&!Portrait;
    if (bActionAnchorsApplied && bActionPortraitLayout==Portrait && bAppliedWorldLayout==Compact) return;
    HeaderPanelSlot->SetAnchors(Compact?FAnchors(.02f,.02f,.64f,.30f):FAnchors(.02f,.02f,.98f,.25f));
    ActionPanelSlot->SetAnchors(Compact?FAnchors(.58f,.48f,.98f,.98f):FAnchors(.02f,Portrait?.55f:.61f,.98f,.98f));
    bActionAnchorsApplied=true; bActionPortraitLayout=Portrait; bAppliedWorldLayout=Compact;
}
void UOGNativeBattleWidget::AddTargetCard(const FString& Name,const FString& Context,const FString& Vitality,
    int32 Index,FName Action,bool Enabled,bool Selected,TOptional<float> KnownHealth)
{
    auto* Bounds=WidgetTree->ConstructWidget<USizeBox>(); Bounds->SetWidthOverride(192); Bounds->SetMinDesiredHeight(86);
    Targets->AddChild(Bounds);
    auto* Button=WidgetTree->ConstructWidget<UOGNativeBattleButton>();
    Button->Screen=this; Button->Command=Action; Button->TargetIndex=Index; Button->SetIsEnabled(Enabled);
    StampButton(*Button);
    Button->OnClicked.AddDynamic(Button,&UOGNativeBattleButton::Invoke); FOGNativeUiStyle::SkinButton(*Button);
    auto* Column=WidgetTree->ConstructWidget<UVerticalBox>();
    const auto Text=[&](const FString& Value,int32 Size,const FLinearColor& Color)
    {
        auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Value));
        Label->SetFont(BattleFont(Size)); Label->SetAutoWrapText(true); Label->SetColorAndOpacity(Color);
        Column->AddChildToVerticalBox(Label)->SetPadding(FMargin(0,1));
    };
    Text(Name,17,Selected?Gold:Pale); Text(Context,13,Selected?Gold:FLinearColor(.68f,.67f,.72f,1));
    Text(Vitality,14,Pale);
    if (KnownHealth.IsSet())
    {
        auto* Meter=WidgetTree->ConstructWidget<UProgressBar>(); Meter->SetPercent(KnownHealth.GetValue());
        Meter->SetFillColorAndOpacity(KnownHealth.GetValue()<=.25f?FLinearColor(.82f,.25f,.30f,1):FLinearColor(.28f,.72f,.60f,1));
        Meter->SetVisibility(ESlateVisibility::HitTestInvisible);
        auto* Line=WidgetTree->ConstructWidget<USizeBox>(); Line->SetHeightOverride(4); Line->AddChild(Meter);
        Column->AddChildToVerticalBox(Line)->SetPadding(FMargin(0,3));
    }
    if (auto* Slot=Cast<UButtonSlot>(Button->AddChild(Column))) Slot->SetPadding(FMargin(10,8));
    Bounds->AddChild(FOGNativeUiStyle::Surface(*WidgetTree,Button,EOGNativeSurface::Action,Selected));
}
void UOGNativeBattleWidget::Refresh()
{
    const FString ThemeSignatureBefore=Signature;
    ON_SCOPE_EXIT { if (Signature!=ThemeSignatureBefore) if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this); };

    if (!Heading) return;
    if (!Character.IsValid()) { SetVisibility(ESlateVisibility::Collapsed); return; }
    auto* Body=Character.Get();
    const auto* GI=Body->GetGameInstance();
    const auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Core || !Core->IsCoreReady() || !Battle || !Session ||
        Core->GetOwnedBattleRulerId()!=Session->BoundRulerId ||
        Battle->GetState().Status==EOGTurnBattleStatus::NotStarted)
    { CloseTurnInspection(); SetVisibility(ESlateVisibility::Collapsed); return; }
    const auto& State=Battle->GetState();
    RenderedSource=FOGEntityId();
    ApplyCombatLayout(State.ExecutionMode==EOGCombatExecutionMode::World && State.Status!=EOGTurnBattleStatus::Completed);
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
            RenderFormationInspection(*Battle, *Session, *Core);
            return;
        }
        CloseTurnInspection();
    }
    if (State.Status==EOGTurnBattleStatus::Completed)
    {
        bEditingTactics=false;
        if (TimelineFrame) TimelineFrame->SetVisibility(ESlateVisibility::Collapsed);
        const auto& Outcome=Core->GetLastNativeBattleOutcome();
        if (Outcome.BattleId!=State.BattleId || !Outcome.CompletionEventId.IsValid() || DismissedResultReceipt==Outcome.CompletionEventId)
        { SetVisibility(ESlateVisibility::Collapsed); return; }
        SetVisibility(ESlateVisibility::SelfHitTestInvisible);
        const FString ResultKey=TEXT("result|")+Outcome.CompletionEventId.ToString()+FString::Printf(TEXT("|%d|%d"),FMath::RoundToInt(ViewWidth),FMath::RoundToInt(ViewHeight))+LastActionMessage;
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
        const float Width=FMath::Max(200.f,ViewWidth*.90f-32.f); Commands->SetWrapSize(Width);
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
                FString Name = Unit.UnitEntityId == Session->BoundRulerId ? TEXT("Ruler") : TEXT("Manifestation");
                const auto* Identity = Session->OwnedRoster.FindByPredicate(
                    [&](const auto& Row) { return Row.IdentityId == Unit.IdentityId; });
                if (Identity && Unit.UnitEntityId != Session->BoundRulerId)
                {
                    if (!Identity->DisplayNameKey.IsEmpty()) Name = Identity->DisplayNameKey;
                    const int32 CopyIndex = Identity->Manifestations.IndexOfByPredicate(
                        [&](const auto& Row) { return Row.ManifestationId == Unit.UnitEntityId; });
                    if (Identity->Manifestations.IsValidIndex(CopyIndex))
                    {
                        const FString& Build = Identity->Manifestations[CopyIndex].BuildLabel;
                        if (!Build.IsEmpty()) Name += TEXT(" · ") + Build;
                        else if (Identity->ManifestationCount > 1)
                            Name += FString::Printf(TEXT(" · %d"), CopyIndex + 1);
                    }
                }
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
            AddResultLine(TEXT("Recent retained combat events"),Gold);
            for (int32 I=Recent.Num()-1; I>=0; --I) AddResultLine(Recent[I],Pale);
        }
        return;
    }
    auto AddRecoveryControls=[&]()
    {
        bEditingTactics=false;
        if (TimelineFrame) TimelineFrame->SetVisibility(ESlateVisibility::Collapsed);
        const float Width=FMath::Max(200.f,ViewWidth*.96f-32.f);
        Commands->SetWrapSize(Width);
        if (State.ExecutionMode==EOGCombatExecutionMode::Turn)
            AddButton(Commands,Core->IsPlayerTurnAutoEnabled()?TEXT("Auto: On"):TEXT("Auto: Off"),
                TEXT("Toggle native turn automation."),TEXT("screen_auto"),INDEX_NONE,
                true,Core->IsPlayerTurnAutoEnabled(),Width);
        AddButton(Commands,TEXT("Pause"),TEXT("Open pause controls."),TEXT("screen_pause"),INDEX_NONE,true,false,Width);
        AddButton(Commands,TEXT("Settings"),TEXT("Open settings."),TEXT("screen_settings"),INDEX_NONE,true,false,Width);
    };
    FOGEntityId Controlled; FString ControlError; AActor* ActualSourceBody=nullptr;
    if (!Body->ReadPlayerBattleCommandSource(Controlled,ActualSourceBody,ControlError))
    {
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
    if (!Source || !IsValid(ActualSourceBody)) { SetVisibility(ESlateVisibility::Collapsed); return; }
    RenderedSource=Controlled;
    SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    const UOGTurnContactActionComponent* PendingContact =
        ActualSourceBody->FindComponentByClass<UOGTurnContactActionComponent>();
    const bool bPerformingAuthoredStrike = PendingContact &&
        PendingContact->IsAwaitingAuthoredContact();
    const bool WorldMode = State.ExecutionMode == EOGCombatExecutionMode::World;
    const int32 Acting = Battle->SelectNextActingUnitIndex();
    const FOGCombatUnitState* Opponent = !WorldMode && State.Units.IsValidIndex(Acting) &&
        State.Units[Acting].TeamIndex != Source->TeamIndex ? &State.Units[Acting] : nullptr;
    const FOGResolvedCombatAction* StagedIntent = nullptr;
    if (Opponent)
        if (const auto* Actor = UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(), State.BattleId,
            Opponent->UnitEntityId))
            if (const auto* Contact = Actor->FindComponentByClass<UOGTurnContactActionComponent>())
                StagedIntent = Contact->ReadStagedAction(State.BattleId, Opponent->UnitEntityId);
    int32 Resource=0,Charge=0; int64 OwnerActions=0;
    Battle->ReadMechanismCommandResources(Source->UnitEntityId,Resource,Charge,OwnerActions);
    FString Key=State.BattleId.ToString()+Source->UnitEntityId.ToString()+
        FString::Printf(TEXT("|%lld|%d|%d|%lld|%d|%d|"),static_cast<long long>(Battle->GetLog().GetNextSequence()),
            Resource,Charge,static_cast<long long>(bEditingTactics ? 0 : Core->GetCanonicalWorldTick()/1000),
            FMath::RoundToInt(ViewWidth),FMath::RoundToInt(ViewHeight))+LastActionMessage;
    if (State.ExecutionMode==EOGCombatExecutionMode::World) Key+=LexToString(State.WorldElapsedMilliseconds/100);
    for (const auto& Id:Body->GetSelectedCanonicalTurnTargets()) Key+=Id.ToString();
    if (Body->HasTargetHudProjectionForHud()) Key+=Body->GetTargetHudProjectionForHud().TargetEntityId.ToString();
    Key+=Core->NativeEncounterRecoveryStatus;
    Key+=Core->IsPlayerTurnAutoEnabled()?TEXT("|AUTO_ON"):TEXT("|AUTO_OFF");
    const bool bRulerCommandInProgress = Core->IsRulerTurnCommandStaged();
    if (bRulerCommandInProgress) Key += TEXT("|RULER_CONTACT");
    Key+=FString::Printf(TEXT("|RATE:%d"), Core->GetPlayerTurnTactics().PlaybackRate);
    Key+=Body->GetCinematicRepeatPolicy().ToString();
    if (bShowingRulerCommands) Key += TEXT("|RULER_COMMANDS|") + RulerCommandFocus.ToString();
    Key+=bPerformingAuthoredStrike ? TEXT("|AUTHORED_CONTACT_PENDING") :
        TEXT("|AUTHORED_CONTACT_IDLE");
    if (StagedIntent) Key += StagedIntent->ActionId.ToString();
    if (Key==Signature) return;
    Signature=Key;
    FOGNativeBattleCommandSet Set; FString Error;
    if (!Body->ReadOwnedLuminousBattleCommands(Set,Error))
    { Heading->SetText(FText::FromString(TEXT("ENCOUNTER"))); Feedback->SetText(FText::FromString(CombatFailure(Error))); Resources->SetText(FText::GetEmpty()); LiveButtons.Reset(); Targets->ClearChildren(); Commands->ClearChildren(); AddRecoveryControls(); return; }
    if (WorldMode) bEditingTactics=false;
    if (TimelineFrame)
    {
        if (WorldMode || bEditingTactics) TimelineFrame->SetVisibility(ESlateVisibility::Collapsed);
        else RefreshTurnTimeline(*Battle, *Session, *Source, Core->GetPlayerTurnTactics().PlaybackRate);
    }
    const bool Own=(WorldMode || (State.Units.IsValidIndex(Acting) && State.Units[Acting].UnitEntityId==Source->UnitEntityId)) &&
        Source->CanAct() && Body->IsFoundationWorldInputAllowed() &&
        !Core->IsNativeEncounterAwaitingWorldRebind() &&
        !bPerformingAuthoredStrike && !bRulerCommandInProgress;
    Heading->SetText(FText::FromString(
        bPerformingAuthoredStrike ? TEXT("ACTION IN PROGRESS") :
        WorldMode ? TEXT("WORLD COMBAT") : Core->IsPlayerTurnAutoEnabled()?TEXT("AUTO COMBAT") : Own ? TEXT("YOUR TURN") :
        TEXT("OPPONENT / ALLY TURN")));
    FString ResourceText=FString::Printf(TEXT("HP %s / %s"),*FOGUiNumberFormatter::Format(Source->CurrentHp, true, true), *FOGUiNumberFormatter::Format(Source->Stats.MaxHp, true, true));
    if (!Set.ResourceLabel.IsEmpty())
        ResourceText+=FString::Printf(TEXT("   |   %s %d / %d   |   Ultimate %d%% / %d%%"),
            *Set.ResourceLabel,Resource,Set.ResourceCap,Charge,Set.ChargeCap);
    for (const auto& Value:Source->BattleResources)
        ResourceText+=FString::Printf(TEXT("   |   %s %lld / %lld"),*Value.DisplayName.ToString(),
            static_cast<long long>(Value.Value),static_cast<long long>(Value.Maximum));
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
        UltimateBar->SetVisibility(Set.ChargeCap>0?ESlateVisibility::HitTestInvisible:ESlateVisibility::Collapsed);
        UltimateBar->SetPercent(Set.ChargeCap>0?FMath::Clamp(static_cast<float>(Charge)/Set.ChargeCap,0.f,1.f):0.f);
        UltimateBar->SetFillColorAndOpacity(UOGReactiveUiSubsystem::Find(this)?UOGReactiveUiSubsystem::Find(this)->GetPalette().Accent:Gold);
    }
    Feedback->SetText(FText::FromString(bPerformingAuthoredStrike ?
        TEXT("Your character is performing an action. It can still be interrupted.") :
        LastActionMessage.IsEmpty()?
        TEXT("Choose a primary target. Area effects include every eligible field participant."):LastActionMessage));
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
    LiveButtons.Reset(); Targets->ClearChildren(); Commands->ClearChildren();
    // One actor pass per refresh; expose only existing native battle bodies.
    TMap<FOGEntityId,AActor*> Bodies; TSet<FOGEntityId> AmbiguousBodies;
    for (TActorIterator<AActor> It(GetWorld());It;++It)
    {
        AActor* Actor=*It; if (!IsValid(Actor)) continue;
        const auto* Binding=Actor->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
        if (!Binding || Binding->GetBoundBattleId()!=State.BattleId || !Binding->GetBoundUnitId().IsValid()) continue;
        const auto Id=Binding->GetBoundUnitId();
        if (Bodies.Contains(Id)) AmbiguousBodies.Add(Id);
        else Bodies.Add(Id,Actor);
    }
    if (!Bodies.Contains(Source->UnitEntityId)) Bodies.Add(Source->UnitEntityId,ActualSourceBody);
    for (int32 I=0;I<State.Units.Num();++I)
    {
        const auto& Unit=State.Units[I];
        const bool bDefeatedAlly=Unit.Presence==EOGCombatPresence::Defeated &&
            !Unit.IsAlive() && Unit.TeamIndex==Source->TeamIndex;
        const bool bCommandReserve = bShowingRulerCommands && Unit.TeamIndex == Source->TeamIndex &&
            Unit.Presence == EOGCombatPresence::Reserve && Unit.IsAlive();
        if (Unit.Presence!=EOGCombatPresence::Active && !bDefeatedAlly && !bCommandReserve) continue;
        const bool Selected = bShowingRulerCommands ? RulerCommandFocus == Unit.UnitEntityId :
            Body->IsOwnedBattleTargetSelected(Unit.UnitEntityId);
        const bool Ally=Unit.TeamIndex==Source->TeamIndex;
        const FString Side=Unit.UnitEntityId==Source->UnitEntityId?TEXT("Controlled"):Ally?TEXT("Ally"):TEXT("Opponent");
        const bool Embodied=Bodies.Contains(Unit.UnitEntityId) && !AmbiguousBodies.Contains(Unit.UnitEntityId);
        const FString Suffix=bDefeatedAlly?TEXT(" · Defeated"):
            bCommandReserve?TEXT(" · Reserve"):!Embodied?TEXT(" · Unavailable"):Selected?TEXT(" · Selected"):TEXT("");
        FString HpLine=Unit.TeamIndex==Source->TeamIndex
            ?FString::Printf(TEXT("HP %s / %s"),
                *FOGUiNumberFormatter::Format(Unit.CurrentHp, true, true), *FOGUiNumberFormatter::Format(Unit.Stats.MaxHp, true, true))
            :TEXT("HP Unknown");
        // Never expose unobserved opponent HP from the privileged battle
        // resolver. Use only the actual knowledge-scoped HUD projection.
        if (Unit.TeamIndex!=Source->TeamIndex)
        {
            const FOGWorldTargetViewModel* Observed=nullptr;
            if (Body->HasTargetHudProjectionForHud() &&
                Body->GetTargetHudProjectionForHud().TargetEntityId==Unit.UnitEntityId)
                Observed=&Body->GetTargetHudProjectionForHud();
            if (!Observed)
                for (const auto& Other:Body->GetSecondaryTargetHudProjectionsForHud())
                    if (Other.TargetEntityId==Unit.UnitEntityId) { Observed=&Other;break; }
            if (Observed && !Observed->HpDisplay.IsEmpty())
                HpLine=Observed->HpDisplay;
        }
        // Targetability is not turn eligibility: a living incapacitated or
        // stunned opponent is still a valid target for an authored ability.
        // The canonical action validator determines actual ability targets.
        const FString Name=Ally?OwnedCombatantName(Unit,*Session):FString::Printf(TEXT("Opponent %d"),I+1);
        FString Context=Side+Suffix;
        if (!WorldMode && Ally && Unit.CanAct())
        {
            const FString Next=ReadImmediateSuccessor(State,Unit,*Session);
            if (!Next.IsEmpty()) Context+=TEXT("\nNext · ")+Next;
        }
        // Never infer an enemy health percentage from the privileged battle state.
        TOptional<float> Meter;
        if (Ally) Meter=HealthFraction(Unit.CurrentHp,Unit.Stats.MaxHp);
        AddTargetCard(Name,Context,HpLine,I,bShowingRulerCommands?FName(TEXT("ruler_command_target")):NAME_None,
            bShowingRulerCommands?(Unit.IsLivingFieldTarget()||bCommandReserve):
                Own&&(bDefeatedAlly||(Unit.IsAlive()&&Embodied)),Selected,Meter);
    }
    const bool Portrait=ViewWidth<ViewHeight;
    const float Available=FMath::Max(180.f,ViewWidth*(WorldMode&&!Portrait?.40f:.96f)-32.f);
    Commands->SetWrapSize(Available);
    const float Width=Portrait?Available:WorldMode?FMath::Max(88.f,(Available-8.f)/2.f):FMath::Max(180.f,(Available-16.f)/3.f);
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
        Targets->SetScrollOffset(TargetOffset);
        ActionScroll->SetScrollOffset(ActionOffset);
        return;
    }
    if (bEditingTactics)
    {
        Targets->ClearChildren();
        Heading->SetText(FText::FromString(TEXT("TURN TACTICS")));
        Feedback->SetText(FText::FromString(LastActionMessage.IsEmpty()
            ? TEXT("Team policies take priority. Compatible global rules follow in order. The preset ranks the remaining legal actions.")
            : LastActionMessage));
        DisplayedTacticsForm = Source->SkillSet.CurrentForm;
        DisplayedTactics = Core->GetPlayerTurnTactics();
        DisplayedCommands = Set.Commands;
        FString TeamError;
        if (!Core->ReadOwnedBattleTeam(Source->TeamIndex, DisplayedTeam, TeamError))
            Feedback->SetText(FText::FromString(CombatFailure(TeamError)));
        ShowTurnTactics(Set, Width);
        ActionScroll->SetScrollOffset(ActionOffset);
        return;
    }
    TArray<FOGEntityId> Selected=Body->GetSelectedCanonicalTurnTargets();
    if (Selected.IsEmpty() && Body->HasTargetHudProjectionForHud()) Selected.Add(Body->GetTargetHudProjectionForHud().TargetEntityId);
    for (const auto& Command:Set.Commands)
    {
        FOGResolvedCombatAction Proposal,Expanded; Command.BuildAction(*Source,Selected,Proposal);
        FString Reason; bool Enabled=false;
        if (WorldMode)
        {
            const auto* Timing=Battle->FindWorldAbility(*Source,Command.SkillId);
            Enabled=Own && Timing && Battle->CanBeginWorldAbility(Proposal,Reason);
            Expanded=Proposal;
            if (!Timing) Reason=TEXT("This ability is unavailable here.");
            else if (!Enabled && Reason.IsEmpty()) Reason=TEXT("Current action or cooldown is active.");
            const int64 Cooldown=Battle->GetWorldAbilityReadyAt(Source->UnitEntityId,Command.SkillId)-State.WorldElapsedMilliseconds;
            if (Cooldown>0) Reason=FString::Printf(TEXT("Ready in %.1f s"),Cooldown/1000.0);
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
                if (!bDefeatedAlly &&
                    (!Bodies.Contains(Id) || AmbiguousBodies.Contains(Id)))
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
        if (!Own) Reason=bPerformingAuthoredStrike ?
            TEXT("Your current attack is still in progress.") :
            TEXT("Available on this character's next turn.");
        if (!WorldMode && Own && !Enabled && Expanded.TargetUnitIds.IsEmpty()) Reason=TEXT("Select a primary target.");
        const FString CommandName=Command.Label.IsEmpty()||Command.Label==Command.SkillId.ToString()?
            UOGNativeUiContentDefinition::LabelOr(TEXT("ability"),Command.SkillId,FText::FromString(TEXT("Ability"))).ToString():Command.Label;
        const FString Label=CommandName+(Own && !Enabled?TEXT("\n")+Reason:FString());
        auto* Control=AddButton(Commands,Label,Enabled?Command.Hint:Reason,Command.Id,INDEX_NONE,Enabled,false,Width);
        Control->PresentedSkill=Command.SkillId;
        Control->PresentedBranch=Command.Branch;
        Control->PresentedMode=Command.Mode;
    }
    // v0.36 AH.8: World/Turn hybrid phases are encounter-owned mechanics,
    // never an unrestricted player button. The boss phase controller/actual
    // authoritative battle transition is responsible for changing modes.
    // Current UMG reflects the canonical execution mode without changing it.
    if (!WorldMode)
    {
        AddButton(Commands,Core->IsPlayerTurnAutoEnabled()?TEXT("Auto: On"):TEXT("Auto: Off"),
            TEXT("Automatically play your legal turns. Manual input disables Auto."),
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
    Targets->SetScrollOffset(TargetOffset); ActionScroll->SetScrollOffset(ActionOffset);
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
            const auto* Identity = Session.OwnedRoster.FindByPredicate(
                [&](const auto& Row) { return Row.IdentityId == Unit.IdentityId; });
            if (Identity && !Identity->DisplayNameKey.IsEmpty()) return Identity->DisplayNameKey;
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

void UOGNativeBattleWidget::ShowTurnTactics(const FOGNativeBattleCommandSet& Set, float Width)
{
    auto Button = [&](const FString& Label, const FString& Hint, const TCHAR* Command,
                      int32 Index = INDEX_NONE, bool Enabled = true, bool Selected = false)
    {
        AddButton(Commands, Label, Hint, FName(Command), Index, Enabled, Selected, Width);
    };
    Button(TEXT("Back to battle"), TEXT("Close tactics."), TEXT("screen_tactics"));
    Button(FString::Printf(TEXT("Quick preset · %s"), TurnPresetLabel(DisplayedTactics.Preset)),
        TEXT("Choose how Auto ranks legal actions when no rule applies."), TEXT("tactics_preset"));
    Button(TEXT("New global policy"), TEXT("Use with any compatible character."),
        TEXT("tactics_new_global"));
    Button(TEXT("New policy for this team"), TEXT("Match the current owned lineup, including reserves."),
        TEXT("tactics_new_team"), INDEX_NONE, !DisplayedTeam.IsEmpty());

    const FOGPlayerTurnPolicy* Selected = nullptr;
    int32 SelectedIndex = INDEX_NONE;
    for (int32 Index = 0; Index < DisplayedTactics.Policies.Num(); ++Index)
    {
        const FOGPlayerTurnPolicy& Policy = DisplayedTactics.Policies[Index];
        const bool bSelected = Policy.Id == SelectedTurnPolicy;
        const TCHAR* Scope = Policy.Team.IsEmpty() ? TEXT("Global") :
            Policy.Team == DisplayedTeam ? TEXT("This team") : TEXT("Other team");
        Button(FString::Printf(TEXT("%s · %s"), *Policy.Label, Scope),
            TEXT("Edit this policy and its ordered rules."), TEXT("tactics_select"), Index, true, bSelected);
        if (bSelected)
        {
            Selected = &Policy;
            SelectedIndex = Index;
        }
    }
    if (!Selected) return;

    auto* Bounds = WidgetTree->ConstructWidget<USizeBox>();
    Bounds->SetWidthOverride(Width);
    Bounds->SetMinDesiredHeight(48.f);
    auto* Name = WidgetTree->ConstructWidget<UEditableTextBox>();
    Name->SetText(FText::FromString(Selected->Label));
    Name->SetHintText(FText::FromString(TEXT("Policy name")));
    Name->OnTextCommitted.AddDynamic(this, &UOGNativeBattleWidget::CommitTurnPolicyName);
    Bounds->AddChild(Name);
    Commands->AddChildToWrapBox(Bounds);
    Button(TEXT("Raise policy priority"), TEXT("Move this policy earlier in its scope."),
        TEXT("tactics_policy_up"), INDEX_NONE, SelectedIndex > 0);
    Button(TEXT("Delete policy"), TEXT("Remove this policy and its rules."), TEXT("tactics_policy_delete"));

    Button(TacticHpPercent == 100 ? FString(TEXT("Own HP · any")) :
        FString::Printf(TEXT("Own HP ≤ %d%%"), TacticHpPercent),
        TEXT("Set the acting character’s HP condition."), TEXT("tactics_condition"));
    Button(FString::Printf(TEXT("Target · %s"), TurnFocusLabel(TacticFocus)),
        TEXT("Set the condition on the primary target."), TEXT("tactics_focus"));
    Button(TacticFocusHpPercent == 100 ? FString(TEXT("Target HP · any")) :
        FString::Printf(TEXT("Target HP ≤ %d%%"), TacticFocusHpPercent),
        TEXT("Set the primary target’s HP condition."), TEXT("tactics_focus_hp"));

    for (int32 Index = 0; Index < Selected->Rules.Num(); ++Index)
    {
        const FOGPlayerTurnRule& Rule = Selected->Rules[Index];
        const auto* Compatible = Set.Commands.FindByPredicate([&](const auto& Entry) { return Rule.Matches(Entry); });
        FString Label = FString::Printf(TEXT("%d. %s · %s"), Index+1,
            Compatible ? *Compatible->Label : *Rule.Label, TurnFocusLabel(Rule.Focus));
        if (Rule.MaximumOwnHpPercent < 100)
            Label += FString::Printf(TEXT(" · own HP ≤ %d%%"), Rule.MaximumOwnHpPercent);
        if (Rule.MaximumFocusHpPercent < 100)
            Label += FString::Printf(TEXT(" · target HP ≤ %d%%"), Rule.MaximumFocusHpPercent);
        if (!Compatible) Label += TEXT(" · other kit");
        Button(Label, TEXT("Edit the conditions on this rule."), TEXT("tactics_edit"), Index, true,
            EditedRuleIndex == Index);
        Button(FString::Printf(TEXT("Raise rule %d"),Index+1), TEXT("Run this rule earlier."),
            TEXT("tactics_up"), Index, Index > 0);
        Button(FString::Printf(TEXT("Remove rule %d"),Index+1), TEXT("Remove this rule."),
            TEXT("tactics_remove"), Index);
    }
    if (Selected->Rules.IsValidIndex(EditedRuleIndex))
    {
        Button(TEXT("Save rule conditions"), TEXT("Apply the displayed conditions to this rule."),
            TEXT("tactics_update_rule"));
        Button(TEXT("Cancel rule edit"), TEXT("Discard these rule condition changes."), TEXT("tactics_cancel_edit"));
    }
    else
    {
        for (int32 Index = 0; Index < Set.Commands.Num(); ++Index)
        {
            const FOGNativeBattleCommand& Candidate = Set.Commands[Index];
            Button(TEXT("Add · ")+Candidate.Label, Candidate.Hint, TEXT("tactics_add"), Index);
        }
    }
}

void UOGNativeBattleWidget::SaveTurnTactics(const FOGPlayerTurnTactics& Replacement)
{
    if (FOGPlayerTurnTactics::Save(DisplayedTactics, Replacement, LastActionMessage))
        LastActionMessage = TEXT("Tactics saved.");
    else LastActionMessage=CombatFailure(LastActionMessage);
}

void UOGNativeBattleWidget::CommitTurnPolicyName(const FText& Name, ETextCommit::Type CommitMethod)
{
    if (!bEditingTactics || CommitMethod != ETextCommit::OnEnter) return;
    auto Replacement = DisplayedTactics;
    auto* Policy = Replacement.Policies.FindByPredicate([&](const auto& Entry) { return Entry.Id == SelectedTurnPolicy; });
    const FString Label = Name.ToString().TrimStartAndEnd();
    if (!Policy || Label.IsEmpty()) return;
    Policy->Label = Label;
    SaveTurnTactics(Replacement);
    Signature.Reset();
}

void UOGNativeBattleWidget::EditTurnTactics(FName Command, int32 RuleIndex)
{
    LastActionMessage.Reset();
    if (Command == TEXT("tactics_condition")) { TacticHpPercent = CycleTurnHpThreshold(TacticHpPercent); return; }
    if (Command == TEXT("tactics_focus_hp")) { TacticFocusHpPercent = CycleTurnHpThreshold(TacticFocusHpPercent); return; }
    if (Command == TEXT("tactics_focus"))
    {
        TacticFocus = TacticFocus == EOGPlayerTurnFocus::DefeatedAlly ? EOGPlayerTurnFocus::Any :
            static_cast<EOGPlayerTurnFocus>(static_cast<uint8>(TacticFocus) + 1);
        return;
    }
    if (Command == TEXT("tactics_cancel_edit")) { EditedRuleIndex = INDEX_NONE; return; }
    if (Command == TEXT("tactics_select"))
    {
        if (DisplayedTactics.Policies.IsValidIndex(RuleIndex))
            SelectedTurnPolicy = DisplayedTactics.Policies[RuleIndex].Id;
        EditedRuleIndex = INDEX_NONE;
        return;
    }

    auto Replacement = DisplayedTactics;
    if (Command == TEXT("tactics_preset"))
    {
        Replacement.Preset = Replacement.Preset == EOGPlayerTurnPreset::Recovery ? EOGPlayerTurnPreset::Balanced :
            static_cast<EOGPlayerTurnPreset>(static_cast<uint8>(Replacement.Preset) + 1);
        SaveTurnTactics(Replacement);
        return;
    }
    if (Command == TEXT("tactics_new_global") || Command == TEXT("tactics_new_team"))
    {
        FOGPlayerTurnPolicy Policy;
        const bool bTeam = Command == TEXT("tactics_new_team");
        if (bTeam && DisplayedTeam.IsEmpty()) return;

        Policy.Id = FGuid::NewGuid();
        Policy.Label = FString::Printf(TEXT("%s policy %d"), bTeam ? TEXT("Team") : TEXT("Global"),
            Replacement.Policies.Num() + 1);
        if (bTeam) Policy.Team = DisplayedTeam;
        SelectedTurnPolicy = Policy.Id;
        EditedRuleIndex = INDEX_NONE;
        Replacement.Policies.Add(MoveTemp(Policy));
        SaveTurnTactics(Replacement);
        return;
    }

    const int32 PolicyIndex = Replacement.Policies.IndexOfByPredicate(
        [&](const auto& Entry) { return Entry.Id == SelectedTurnPolicy; });
    if (!Replacement.Policies.IsValidIndex(PolicyIndex)) return;
    if (Command == TEXT("tactics_policy_delete") || Command == TEXT("tactics_policy_up"))
    {
        if (Command == TEXT("tactics_policy_delete"))
        {
            Replacement.Policies.RemoveAt(PolicyIndex);
            SelectedTurnPolicy.Invalidate();
        }
        else if (PolicyIndex > 0)
            Replacement.Policies.Swap(PolicyIndex, PolicyIndex - 1);
        EditedRuleIndex = INDEX_NONE;
        SaveTurnTactics(Replacement);
        return;
    }

    auto& Rules = Replacement.Policies[PolicyIndex].Rules;
    if (Command == TEXT("tactics_edit"))
    {
        if (!Rules.IsValidIndex(RuleIndex)) return;
        const FOGPlayerTurnRule& Rule = Rules[RuleIndex];
        TacticHpPercent = Rule.MaximumOwnHpPercent;
        TacticFocus = Rule.Focus;
        TacticFocusHpPercent = Rule.MaximumFocusHpPercent;
        EditedRuleIndex = RuleIndex;
        return;
    }
    if (Command == TEXT("tactics_up") || Command == TEXT("tactics_remove"))
    {
        if (!Rules.IsValidIndex(RuleIndex)) return;
        if (Command == TEXT("tactics_remove")) Rules.RemoveAt(RuleIndex);
        else if (RuleIndex > 0) Rules.Swap(RuleIndex, RuleIndex - 1);
        EditedRuleIndex = INDEX_NONE;
    }
    else
    {
        FOGPlayerTurnRule Rule;
        const bool bUpdate = Command == TEXT("tactics_update_rule");
        if (bUpdate)
        {
            if (!Rules.IsValidIndex(EditedRuleIndex)) return;
            Rule = Rules[EditedRuleIndex];
        }
        else
        {
            if (Command != TEXT("tactics_add") || !DisplayedCommands.IsValidIndex(RuleIndex)) return;
            const FOGNativeBattleCommand& Displayed = DisplayedCommands[RuleIndex];
            FOGNativeBattleCommandSet Set;
            if (!Character->ReadOwnedLuminousBattleCommands(Set, LastActionMessage) ||
                Set.ApprovedSkills.CurrentForm != DisplayedTacticsForm) return;
            const auto* Candidate = Set.Commands.FindByPredicate(
                [&](const auto& Entry) { return Entry.Id == Displayed.Id && Entry.SkillId == Displayed.SkillId; });
            if (!Candidate) return;
            Rule.Skill = Candidate->SkillId;
            Rule.Command = Candidate->Id;
            Rule.Label = Candidate->Label;
        }
        Rule.MaximumOwnHpPercent = TacticHpPercent;
        Rule.Focus = TacticFocus;
        Rule.MaximumFocusHpPercent = TacticFocusHpPercent;
        for (int32 Index = 0; Index < Rules.Num(); ++Index)
        {
            if (bUpdate && Index == EditedRuleIndex) continue;
            const FOGPlayerTurnRule& Entry = Rules[Index];
            if (Entry.Skill == Rule.Skill && Entry.Command == Rule.Command && Entry.Focus == Rule.Focus &&
                Entry.MaximumOwnHpPercent == Rule.MaximumOwnHpPercent &&
                Entry.MaximumFocusHpPercent == Rule.MaximumFocusHpPercent)
            {
                LastActionMessage = TEXT("This condition is already in the policy.");
                return;
            }
        }
        if (bUpdate) Rules[EditedRuleIndex] = MoveTemp(Rule);
        else Rules.Add(MoveTemp(Rule));
        EditedRuleIndex = INDEX_NONE;
    }
    SaveTurnTactics(Replacement);
}

void UOGNativeBattleWidget::ActivatePresented(const UOGNativeBattleButton& Button)
{
    if (!Character.IsValid() || !IsVisible() || Button.PresentedSignature!=Signature) return;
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
    const bool bTarget=Button.Command.IsNone() || Button.Command==TEXT("ruler_command_target") ||
        Button.Command==TEXT("formation_unit");
    if (bTarget && (!State.Units.IsValidIndex(Button.TargetIndex) ||
        State.Units[Button.TargetIndex].UnitEntityId!=Button.PresentedTarget)) { Reject(); return; }
    const bool bRulerIssue=Button.Command==TEXT("ruler_command_issue");
    if (bRulerIssue && (!State.RulerCommandSlots.IsValidIndex(Button.TargetIndex) ||
        State.RulerCommandSlots[Button.TargetIndex]!=Button.PresentedRulerCommand ||
        RulerCommandFocus!=Button.PresentedTarget)) { Reject(); return; }
    if (Button.PresentedSkill.IsValid() || bRulerIssue ||
        (bTarget && Button.Command!=TEXT("formation_unit")))
    {
        FOGEntityId Source; AActor* Actual=nullptr; FString Error;
        if (!Character->ReadPlayerBattleCommandSource(Source,Actual,Error) ||
            Source!=Button.PresentedSource || !IsValid(Actual) ||
            (State.ExecutionMode==EOGCombatExecutionMode::Turn &&
             Battle->GetLog().GetNextSequence()!=Button.PresentedTurnSequence)) { Reject(); return; }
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
        }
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
        EditedRuleIndex=INDEX_NONE;
        if (bEditingTactics && !SelectedTurnPolicy.IsValid() && !Core->GetPlayerTurnTactics().Policies.IsEmpty())
            SelectedTurnPolicy=Core->GetPlayerTurnTactics().Policies[0].Id;
        ActionScroll->SetScrollOffset(0);
        LastActionMessage.Reset();
        Signature.Reset(); Refresh(); return;
    }
    if (bEditingTactics && Command!=TEXT("screen_settings") && Command!=TEXT("screen_auto") && Command!=TEXT("screen_pause"))
    {
        EditTurnTactics(Command,TargetIndex);
        Signature.Reset(); Refresh(); return;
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
        if (auto* Panel=CreateWidget<UOGNativeCombatHistoryWidget>(Player,UOGNativeCombatHistoryWidget::StaticClass()))
        {
            Panel->AddToViewport(90); Panel->Open(BattleId);
        }
        return;
    }
    if (Command==TEXT("screen_results_close"))
    {
        const auto* Game=Character->GetGameInstance(); const auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        if (Core) DismissedResultReceipt=Core->GetLastNativeBattleOutcome().CompletionEventId;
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
    FString Error; const bool Accepted=TargetIndex!=INDEX_NONE?
        Character->SelectOwnedLuminousBattleTarget(TargetIndex,Error):
        Character->SubmitApprovedLuminousWorldCommand(Command,Error);
    LastActionMessage=Accepted?FString():CombatFailure(Error);
    Signature.Reset(); Refresh();
}
void UOGNativeBattleWidget::NativeTick(const FGeometry& Geometry,float DeltaSeconds)
{
    Super::NativeTick(Geometry,DeltaSeconds);
    const auto Size=Geometry.GetLocalSize(); ViewWidth=Size.X; ViewHeight=Size.Y;
    // Changing Canvas anchors every frame invalidates layout and can
    // interrupt gamepad focus on Android. Re-anchor only when the screen
    // actually changes between portrait and landscape.
    ApplyCombatLayout(bWorldCombatLayout);
    RefreshElapsed+=DeltaSeconds;
    if (RefreshElapsed>=.2f)
    {
        // Do not destroy a native button underneath a player's held touch.
        // On release ActivatePresented still validates the live battle,
        // command, source, target and turn sequence before dispatch.
        LiveButtons.RemoveAll([](const auto& Button){return !Button.IsValid();});
        if (!LiveButtons.ContainsByPredicate([&](const auto& Button)
            { return Button.IsValid() && Button->PresentedSignature==Signature && Button->IsPressed(); }))
        { RefreshElapsed=0; Refresh(); }
    }
}
