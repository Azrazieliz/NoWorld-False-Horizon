#include "UI/OGNativeCombatHistoryWidget.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGNativeUiContent.h"
#include "UI/OGUiViewModels.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/SafeZone.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "InputCoreTypes.h"
#include "Misc/CoreDelegates.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"

void UOGCombatHistoryActionButton::Invoke() { if (Panel) Panel->Invoke(Action,Generation); }

void UOGNativeCombatHistoryWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized(); SetIsFocusable(true);
    auto* Safe=WidgetTree->ConstructWidget<USafeZone>(); WidgetTree->RootWidget=Safe;
    auto* Canvas=WidgetTree->ConstructWidget<UCanvasPanel>(); Safe->AddChild(Canvas);
    auto* Scrim=WidgetTree->ConstructWidget<UBorder>(); Scrim->SetBrushColor(FLinearColor(.008f,.009f,.018f,.97f));
    auto* Shield=WidgetTree->ConstructWidget<UButton>(); FOGNativeUiStyle::SkinButton(*Shield); Shield->AddChild(Scrim);
    auto* Slot=Canvas->AddChildToCanvas(Shield); Slot->SetAnchors(FAnchors(0,0,1,1)); Slot->SetOffsets(FMargin(0));
    PageScroll=WidgetTree->ConstructWidget<UScrollBox>(); Body=WidgetTree->ConstructWidget<UVerticalBox>(); PageScroll->AddChild(Body);
    auto* Padding=WidgetTree->ConstructWidget<UBorder>(); Padding->SetBrushColor(FLinearColor::Transparent); Padding->SetPadding(FMargin(20)); Padding->AddChild(PageScroll);
    auto* Frame=FOGNativeUiStyle::Surface(*WidgetTree,Padding,EOGNativeSurface::Panel);
    Slot=Canvas->AddChildToCanvas(Frame); Slot->SetAnchors(FAnchors(.04f,.035f,.96f,.965f)); Slot->SetOffsets(FMargin(0));
}
void UOGNativeCombatHistoryWidget::NativeConstruct()
{
    Super::NativeConstruct(); Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::Release);
    BackgroundHandle=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(this,&ThisClass::Background);
}
void UOGNativeCombatHistoryWidget::NativeDestruct()
{
    ++ViewGeneration;
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(BackgroundHandle); BackgroundHandle.Reset();
    if (Core.IsValid()) { Core->OnCanonicalRuntimeReleasing.RemoveAll(this); Core->CloseHistoricalCombatReplay(); }
    Super::NativeDestruct();
}
void UOGNativeCombatHistoryWidget::Open(const FOGEntityId& FocusBattle)
{
    Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    BoundStore=Core.IsValid()?Core->GetWorldStore():nullptr; FOGCanonicalReadStamp Stamp;
    if (!BoundStore || !Session || !Session->IsBoundToStoredRuler() || !BoundStore->TryGetCanonicalReadStamp(Stamp)) { Release(); return; }
    Owner=Session->BoundRulerId; DatabaseEpoch=Stamp.DatabaseEpoch;
    RematchReview={}; ReviewedRemoval={}; bCommittedRematch=bRefresh=false; Feedback.Reset();
    BoundDestination=static_cast<uint8>(Session->CurrentDestination); FocusedHistory=FocusBattle;
    ReadHistory(); Rebuild(); SetKeyboardFocus();
}
bool UOGNativeCombatHistoryWidget::Resolve(FString& Error) const
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    FOGCanonicalReadStamp Stamp;
    if (!Core.IsValid() || !Core->IsCoreReady() || !BoundStore || Core->GetWorldStore()!=BoundStore ||
        !BoundStore->TryGetCanonicalReadStamp(Stamp) || Stamp.DatabaseEpoch!=DatabaseEpoch || !Session ||
        !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=Owner || static_cast<uint8>(Session->CurrentDestination)!=BoundDestination ||
        (Session->CurrentDestination!=EOGRulerPrimaryDestination::Records && Session->CurrentDestination!=EOGRulerPrimaryDestination::Characters))
    { Error=TEXT("Return to the records of your current World to open combat history."); return false; }
    return true;
}
void UOGNativeCombatHistoryWidget::Release()
{ ++ViewGeneration; BoundStore=nullptr; DatabaseEpoch=0; Owner={}; Close(); }
void UOGNativeCombatHistoryWidget::Close()
{ if (Core.IsValid()) Core->CloseHistoricalCombatReplay(); RemoveFromParent(); }
void UOGNativeCombatHistoryWidget::Background()
{
    ++ViewGeneration;
    if (RematchReview.HistoricalBattleId.IsValid() || ReviewedRemoval.IsValid())
    {
        RematchReview={}; ReviewedRemoval={}; bResetScroll=true;
        Feedback=TEXT("Confirmation closed. Review the current terms again before continuing.");
    }
    bRefresh=true;
}
void UOGNativeCombatHistoryWidget::NavigateBack()
{
    if (bBusy || !IsInViewport() || !IsVisible()) return;
    FString Error;
    if (!Resolve(Error)) { Release(); return; }
    if (bCommittedRematch) { Close(); return; }
    Feedback.Reset();
    if (ReviewedRemoval.IsValid()) ReviewedRemoval={};
    else if (RematchReview.HistoricalBattleId.IsValid()) RematchReview={};
    else if (Core->GetHistoricalCombatReplay())
    {
        if (!SelectedTargets.IsEmpty()) SelectedTargets.Reset();
        else if (SelectedSkill.IsValid()) SelectedSkill={};
        else { Core->CloseHistoricalCombatReplay(); SelectedSource={}; ReadHistory(); }
    }
    else if (FocusedHistory.IsValid()) FocusedHistory={};
    else { Close(); return; }
    ++ViewGeneration; bRefresh=bResetScroll=true;
}
void UOGNativeCombatHistoryWidget::NativeTick(const FGeometry& Geometry,float DeltaSeconds)
{
    Super::NativeTick(Geometry,DeltaSeconds); FString Error;
    if (!Resolve(Error)) { Release(); return; }
    if (bRefresh && !bBusy) { bRefresh=false; Rebuild(); }
}
FReply UOGNativeCombatHistoryWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key)
{
    if (Key.GetKey()==EKeys::Escape || Key.GetKey()==EKeys::Android_Back || Key.GetKey()==EKeys::Gamepad_FaceButton_Right)
    { if (!Key.IsRepeat()) NavigateBack(); return FReply::Handled(); }
    return Super::NativeOnKeyDown(Geometry,Key);
}
void UOGNativeCombatHistoryWidget::ReadHistory()
{
    FString Error;
    if (!Resolve(Error) || !Core->ReadCombatHistory(Histories,Error)) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("combat history"),Error).ToString();
    else if (!Core->ReadSavedHistoricalExercises(SavedExercises,Error))
        Feedback=FOGNativeUiStyle::ActionFailure(TEXT("saved exercises"),Error).ToString();
}
void UOGNativeCombatHistoryWidget::Text(const FString& Value,bool Heading)
{
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Value));
    FOGNativeUiStyle::StyleText(*Label,Heading?EOGNativeTextRole::Heading:EOGNativeTextRole::Body);
    Label->SetAutoWrapText(true);
    Body->AddChildToVerticalBox(Label)->SetPadding(FMargin(0,6));
}
void UOGNativeCombatHistoryWidget::Button(const FString& Caption,const FString& Action,bool Enabled)
{
    auto* Control=WidgetTree->ConstructWidget<UOGCombatHistoryActionButton>(); Control->Panel=this; Control->Action=Action; Control->Generation=ViewGeneration;
    FOGNativeUiStyle::SkinButton(*Control); Control->SetIsEnabled(Enabled && !bBusy);
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Caption));
    FOGNativeUiStyle::StyleText(*Label,EOGNativeTextRole::Body,true); Label->SetJustification(ETextJustify::Center);
    Label->SetAutoWrapText(true);
    auto* Size=WidgetTree->ConstructWidget<USizeBox>(); Size->SetMinDesiredHeight(48); Size->AddChild(Label); Control->AddChild(Size);
    Control->OnClicked.AddDynamic(Control,&UOGCombatHistoryActionButton::Invoke);
    Body->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Control,EOGNativeSurface::Action))->SetPadding(FMargin(0,4));
}
FString UOGNativeCombatHistoryWidget::UnitName(const FOGCombatUnitState& Unit,const FOGHistoricalCombatReplay& Replay) const
{
    FOGNativeUiLabel Label;
    if (Replay.GetHistory().OriginalTeam.Contains(Unit.UnitEntityId) &&
        UOGNativeUiContentDefinition::FindLabel(TEXT("identity"),Unit.IdentityId,Label)) return Label.Label.ToString();
    const auto* Battle=Replay.GetBattle(); const int32 Index=Battle?Battle->GetState().Units.IndexOfByPredicate([&](const auto& Row){return Row.UnitEntityId==Unit.UnitEntityId;}):0;
    return FString::Printf(Replay.GetHistory().OriginalTeam.Contains(Unit.UnitEntityId)?TEXT("Ally %d"):TEXT("Opponent %d"),Index+1);
}
bool UOGNativeCombatHistoryWidget::SelectedAction(const FOGHistoricalCombatReplay& Replay,FOGResolvedCombatAction& Out,FString& Error) const
{
    const auto* Battle=Replay.GetBattle(); const auto* Source=Battle?Battle->GetState().Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==SelectedSource;}):nullptr;
    if (!Source || !SelectedSkill.IsValid()) { Error=TEXT("Choose your acting character and an ability."); return false; }
    TArray<FOGNativeBattleCommand> Commands; if (!Replay.ListCommands(SelectedSource,Commands,Error)) return false;
    const auto* Command=Commands.FindByPredicate([&](const auto& Row){return Row.SkillId==SelectedSkill;});
    if (!Command) { Error=TEXT("Choose an ability from this participant's retained kit."); return false; }
    FOGResolvedCombatAction Request; Command->BuildAction(*Source,SelectedTargets,Request);
    return Battle->ValidateResolvedAction(Request,Out,Error);
}
void UOGNativeCombatHistoryWidget::Rebuild()
{
    if (!Body) return;
    ++ViewGeneration; Body->ClearChildren(); EntityActions.Reset(); SkillActions.Reset();
    if (bResetScroll) { if (PageScroll) PageScroll->ScrollToStart(); SetKeyboardFocus(); bResetScroll=false; }
    Text(TEXT("COMBAT HISTORY"),true); Text(TEXT("Revisit a completed battle with its historical team or with those same individuals as they are now. Historical exercises have no effect on your World, possessions or development."));
    Button(TEXT("CLOSE"),TEXT("close")); if (!Feedback.IsEmpty()) Text(Feedback);
    if (bCommittedRematch)
    {
        Text(TEXT("REAL ENCOUNTER SAVED"),true); Text(TEXT("The rematch has begun. Return to the World to continue it."));
        Button(TEXT("ENTER WORLD"),TEXT("enter-rematch-world")); return;
    }
    if (ReviewedRemoval.IsValid())
    {
        Text(TEXT("REMOVE SAVED EXERCISE?"),true);
        Text(TEXT("Only this exercise's progress will be removed. Its original battle and real World history will remain."));
        Button(TEXT("KEEP EXERCISE"),TEXT("keep-save")); Button(TEXT("REMOVE THIS EXERCISE"),TEXT("confirm-remove"));
        return;
    }
    if (RematchReview.HistoricalBattleId.IsValid())
    {
        Text(TEXT("REAL REMATCH"),true); if (!RematchReview.DisplayName.IsEmpty()) Text(RematchReview.DisplayName.ToString());
        Text(TEXT("This is a real World encounter with the actual current participants. Injury, defeat, death, expenditure and earned rewards persist in your World."));
        if (RematchReview.bAvailable)
        {
            Text(FString::Printf(TEXT("%d current participants. The earlier battle and its rewards are not replayed."),RematchReview.ParticipantCount));
            if (RematchReview.ReconstructedParticipants>0)
                Text(FString::Printf(TEXT("Reconstruction: %d roles now belong to distinct individuals created by a consequence of that battle. The originals are not restored."),RematchReview.ReconstructedParticipants));
            if (RematchReview.RegressedParticipants>0)
                Text(FString::Printf(TEXT("Temporal recurrence: %d participants continue in their actual post-Regression incarnations."),RematchReview.RegressedParticipants));
            if (RematchReview.SingleUseOccurrences>0)
                Text(FString::Printf(TEXT("Entering consumes %d single-use opportunities, regardless of the outcome."),RematchReview.SingleUseOccurrences));
        }
        for (int32 I=0;I<RematchReview.Costs.Num();++I)
        {
            const auto& Cost=RematchReview.Costs[I];
            FOGNativeUiLabel Label; const FString Name=UOGNativeUiContentDefinition::FindLabel(TEXT("resource"),Cost.ResourceId,Label)?
                Label.Label.ToString():FString::Printf(TEXT("Entry resource %d"),I+1);
            FString Line=Name+TEXT(" · spend ")+LexToString(Cost.Amount);
            if (RematchReview.CurrentBalances.IsValidIndex(I)) Line+=TEXT(" · held ")+LexToString(RematchReview.CurrentBalances[I]);
            Text(Line);
        }
        if (!RematchReview.UnavailableReason.IsEmpty()) Text(RematchReview.UnavailableReason);
        Button(TEXT("ENTER REAL REMATCH"),TEXT("confirm-rematch"),RematchReview.bAvailable && !RematchReview.ConfirmationToken.IsEmpty());
        Button(TEXT("RETURN TO COMBAT HISTORY"),TEXT("cancel-rematch")); return;
    }
    if (const auto* Replay=Core.IsValid()?Core->GetHistoricalCombatReplay():nullptr; Replay && Replay->GetBattle())
    { BuildExercise(*Replay); return; }
    Button(TEXT("REFRESH HISTORY"),TEXT("refresh"));
    if (FocusedHistory.IsValid()) Button(TEXT("ALL COMBAT HISTORY"),TEXT("all-history"));
    int32 SavedShown=0;
    for (int32 Index=0;Index<SavedExercises.Num() && SavedShown<HistoryLimit;++Index)
    {
        const auto& Saved=SavedExercises[Index];
        if (FocusedHistory.IsValid() && FocusedHistory!=Saved.HistoricalBattleId) continue;
        const auto* Original=Histories.FindByPredicate([&](const auto& Row){return Row.BattleId==Saved.HistoricalBattleId;});
        if (!Original) continue; // A backup from before this battle cannot lend it fabricated history.
        if (!SavedShown++) Text(TEXT("SAVED EXERCISES"),true);
        FOGNativeUiLabel Label;
        Text(UOGNativeUiContentDefinition::FindLabel(TEXT("encounter"),Saved.EncounterId,Label)?Label.Label.ToString():TEXT("Recorded encounter"),true);
        Text(Saved.Mode==EOGHistoricalTeamMode::Historical?TEXT("Historical team"):TEXT("Evolved team at the start of this exercise"));
        Text(FString::Printf(TEXT("%lld resolved action(s) · %s"),Saved.ActionCount,Saved.bCompleted?TEXT("Concluded"):TEXT("In progress")));
        const FString Resume=TEXT("resume/")+LexToString(Index),Remove=TEXT("remove-save/")+LexToString(Index);
        EntityActions.Add(Resume,Saved.SessionId); EntityActions.Add(Remove,Saved.SessionId);
        Button(Saved.bCompleted?TEXT("REVIEW EXERCISE OUTCOME"):TEXT("CONTINUE EXERCISE"),Resume,Original->bReplayAvailable);
        Button(TEXT("REMOVE SAVED EXERCISE"),Remove);
    }
    if (SavedShown) Text(TEXT("Saved exercises retain their own progress and team state. Removing an exercise leaves the original battle's history intact."));
    if (Histories.IsEmpty()) Text(TEXT("No combat history is available yet. Completed encounters will appear here as you play."));
    int32 Shown=0;
    for (int32 I=0;I<Histories.Num();++I)
    {
        const auto& History=Histories[I]; FOGNativeUiLabel Label;
        if (FocusedHistory.IsValid() && FocusedHistory!=History.BattleId) continue;
        if (!FocusedHistory.IsValid() && Shown>=HistoryLimit) break;
        ++Shown;
        const FString Name=UOGNativeUiContentDefinition::FindLabel(TEXT("encounter"),History.EncounterId,Label)?Label.Label.ToString():TEXT("Recorded encounter");
        Text(Name,true); Text(FString::Printf(TEXT("%d original team member(s) · %s"),History.OriginalTeam.Num(),History.bCompleted?TEXT("Concluded"):TEXT("In progress")));
        Text(History.Availability.ToString());
        const FString Historic=TEXT("historical/")+LexToString(I),Evolved=TEXT("evolved/")+LexToString(I);
        const FString Rematch=TEXT("rematch/")+LexToString(I); EntityActions.Add(Rematch,History.BattleId);
        EntityActions.Add(Historic,History.BattleId); EntityActions.Add(Evolved,History.BattleId);
        Button(TEXT("PLAY HISTORICAL TEAM"),Historic,History.bReplayAvailable);
        Button(TEXT("PLAY CURRENT EVOLVED TEAM"),Evolved,History.bReplayAvailable);
        Button(TEXT("REVIEW REAL REMATCH"),Rematch,History.bCompleted);
    }
    if (!Shown && FocusedHistory.IsValid()) Text(TEXT("The selected contest's history is not available in this World."));
    if ((!FocusedHistory.IsValid() && HistoryLimit<Histories.Num()) || HistoryLimit<SavedExercises.Num())
        Button(TEXT("OLDER ENCOUNTERS & EXERCISES"),TEXT("more"));
    Text(TEXT("Real rematches are available when the encounter's conditions permit another meeting. Current participants, costs, danger and rewards remain real."));
}
void UOGNativeCombatHistoryWidget::BuildExercise(const FOGHistoricalCombatReplay& Replay)
{
    const auto& Battle=*Replay.GetBattle(); const auto& State=Battle.GetState();
    Text(Replay.GetMode()==EOGHistoricalTeamMode::Historical?TEXT("HISTORICAL TEAM"):TEXT("EVOLVED TEAM AT EXERCISE START"),true);
    Text(TEXT("Historical exercise · your choices may produce another outcome. Progress is saved after every resolved action."));
    Button(TEXT("PAUSE & RETURN TO COMBAT HISTORY"),TEXT("history"));
    if (State.Status==EOGTurnBattleStatus::Completed)
    {
        TSet<int32> Living,PlayerTeams;
        for (const auto& Unit:State.Units)
        { if (State.KeepsTeamInContention(Unit)) Living.Add(Unit.TeamIndex); if (Replay.GetHistory().OriginalTeam.Contains(Unit.UnitEntityId)) PlayerTeams.Add(Unit.TeamIndex); }
        bool Won=false; for (const int32 Team:Living) Won|=PlayerTeams.Contains(Team);
        Text(Living.IsEmpty()?TEXT("EXERCISE CONCLUDED · NO REMAINING SIDE"):Won?TEXT("EXERCISE CONCLUDED · YOUR SIDE PREVAILED"):TEXT("EXERCISE CONCLUDED · OPPOSING SIDE PREVAILED"),true);
        Text(TEXT("The original battle and its consequences remain unchanged."));
    }
    const int32 Acting=Battle.SelectNextActingUnitIndex();
    if (State.Units.IsValidIndex(Acting))
    {
        const auto& Actor=State.Units[Acting]; Text(TEXT("Next action: ")+UnitName(Actor,Replay),true);
        if (!Replay.GetHistory().OriginalTeam.Contains(Actor.UnitEntityId)) Button(TEXT("RESOLVE OPPONENT ACTION"),TEXT("opponent"));
        else if (!SelectedSource.IsValid()) SelectedSource=Actor.UnitEntityId;
    }
    for (int32 I=0;I<State.Units.Num();++I)
    {
        const auto& Unit=State.Units[I]; const bool Owned=Replay.GetHistory().OriginalTeam.Contains(Unit.UnitEntityId);
        const FString Presence=Unit.Presence==EOGCombatPresence::Reserve?TEXT("Reserve"):Unit.Presence==EOGCombatPresence::Active?TEXT("Active"):
            Unit.Presence==EOGCombatPresence::Defeated?TEXT("Defeated"):TEXT("Withdrawn");
        FString Line=UnitName(Unit,Replay)+TEXT(" · ")+Presence+TEXT(" · HP ")+FOGUiNumberFormatter::Format(Unit.CurrentHp,true,true)+TEXT(" / ")+FOGUiNumberFormatter::Format(Unit.Stats.MaxHp,true,true);
        if (Owned)
        {
            const FString Select=TEXT("source/")+LexToString(I); EntityActions.Add(Select,Unit.UnitEntityId);
            Button((SelectedSource==Unit.UnitEntityId?TEXT("SELECTED · "):TEXT("COMMAND · "))+Line,Select,State.Status==EOGTurnBattleStatus::Running);
        }
        else Text(Line);
        const FString Target=TEXT("target/")+LexToString(I); EntityActions.Add(Target,Unit.UnitEntityId);
        Button((SelectedTargets.Contains(Unit.UnitEntityId)?TEXT("REMOVE TARGET · "):TEXT("TARGET · "))+UnitName(Unit,Replay),Target,
            State.Status==EOGTurnBattleStatus::Running && Unit.Presence!=EOGCombatPresence::Removed);
    }
    const auto* Source=State.Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==SelectedSource;});
    if (!Source || State.Status!=EOGTurnBattleStatus::Running) return;
    Text(TEXT("Commands · ")+UnitName(*Source,Replay),true);
    for (const auto& Meter:Source->BattleResources)
        Text(Meter.DisplayName.ToString()+FString::Printf(TEXT(" · %lld / %lld"),Meter.Value,Meter.Maximum));
    for (const auto& Effect:Source->NativeEffects)
    {
        const auto* Definition=Battle.FindNativeEffectDefinition(Effect.EffectId); FOGNativeUiLabel Label;
        const FString Name=Definition && !Definition->DisplayName.IsEmpty()?Definition->DisplayName.ToString():
            UOGNativeUiContentDefinition::FindLabel(TEXT("effect"),Effect.EffectId,Label)?Label.Label.ToString():TEXT("Active effect");
        FString Line=Name+FString::Printf(TEXT(" · %d stack(s)"),Effect.Stacks);
        if (Effect.RemainingActions>=0) Line+=FString::Printf(TEXT(" · %lld action(s) remaining"),Effect.RemainingActions);
        if (Definition && (Definition->Mechanic==EOGNativeEffectMechanic::Barrier || Definition->Mechanic==EOGNativeEffectMechanic::OverhealBarrier))
            Line+=TEXT(" · Barrier ")+FOGUiNumberFormatter::Format(Effect.BarrierRemaining,true,true);
        else if (Definition && Definition->Mechanic==EOGNativeEffectMechanic::OverflowHp)
            Line+=TEXT(" · Extra HP ")+FOGUiNumberFormatter::Format(Effect.BarrierRemaining,true,true);
        Text(Line);
    }
    TArray<FOGNativeBattleCommand> Commands; FString Error;
    if (!Replay.ListCommands(SelectedSource,Commands,Error)) { Text(FOGNativeUiStyle::ActionFailure(TEXT("historical commands"),Error).ToString()); return; }
    for (int32 I=0;I<Commands.Num();++I)
    {
        const auto& Command=Commands[I]; FOGNativeUiLabel Label;
        const FString Name=UOGNativeUiContentDefinition::FindLabel(TEXT("skill"),Command.SkillId,Label)?Label.Label.ToString():FString::Printf(TEXT("Ability %d"),I+1);
        const FString Action=TEXT("skill/")+LexToString(I); SkillActions.Add(Action,Command.SkillId);
        Button((SelectedSkill==Command.SkillId?TEXT("SELECTED · "):TEXT("SELECT · "))+Name,Action);
    }
    FOGResolvedCombatAction Action; const bool Ready=SelectedAction(Replay,Action,Error);
    if (!Ready) Text(!SelectedSkill.IsValid()?TEXT("Choose an ability and its targets."):
        TEXT("This ability is unavailable with the current targets, timing or resources."));
    else Text(FString::Printf(TEXT("Ready · %d target(s)."),Action.TargetUnitIds.Num()));
    Button(TEXT("EXECUTE SELECTED ACTION"),TEXT("execute"),Ready); Button(TEXT("CLEAR TARGETS"),TEXT("clear-targets"));
}
void UOGNativeCombatHistoryWidget::Invoke(const FString& Action,uint64 Generation)
{
    if (bBusy || bRefresh || Generation!=ViewGeneration) return;
    if (Action==TEXT("close")) { Close(); return; }
    FString Error; if (!Resolve(Error)) { Release(); return; }
    TGuardValue<bool> Guard(bBusy,true); Feedback.Reset();
    bResetScroll=Action!=TEXT("more") && !Action.StartsWith(TEXT("skill/")) &&
        !Action.StartsWith(TEXT("target/")) && !Action.StartsWith(TEXT("source/")) && Action!=TEXT("clear-targets");
    if (Action==TEXT("refresh")) ReadHistory();
    else if (Action==TEXT("all-history")) FocusedHistory={};
    else if (Action==TEXT("cancel-rematch")) RematchReview={};
    else if (Action==TEXT("keep-save")) ReviewedRemoval={};
    else if (Action==TEXT("confirm-remove") && ReviewedRemoval.IsValid())
    {
        const auto Saved=ReviewedRemoval; ReviewedRemoval={};
        if (!Core->RemoveSavedHistoricalExercise(Saved,Error)) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("saved exercise"),Error).ToString();
        else { Feedback=TEXT("The saved exercise was removed. Its original World history is preserved."); ReadHistory(); }
    }
    else if (Action==TEXT("confirm-rematch") && RematchReview.bAvailable && !RematchReview.ConfirmationToken.IsEmpty())
    {
        const auto Review=MoveTemp(RematchReview); RematchReview={};
        if (!Core->StartCanonicalRematch(Review.HistoricalBattleId,Review.ConfirmationToken,Error))
            Feedback=FOGNativeUiStyle::ActionFailure(TEXT("real rematch"),Error).ToString();
        else
        {
            bCommittedRematch=true; RematchReview={};
            auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
            if (Session && Session->EnterWorld(Error)) { Close(); return; }
            FOGNativeUiStyle::ActionFailure(TEXT("world"),Error);
            Feedback=TEXT("The real rematch is saved. Return to the World when the current character and location are ready.");
        }
    }
    else if (Action==TEXT("enter-rematch-world"))
    {
        auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
        if (Session && Session->EnterWorld(Error)) { Close(); return; }
        Feedback=FOGNativeUiStyle::ActionFailure(TEXT("world"),Error).ToString();
    }
    else if (Action==TEXT("more") && HistoryLimit<=MAX_int32-20) HistoryLimit+=20;
    else if (Action==TEXT("history")) { Core->CloseHistoricalCombatReplay(); SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); ReadHistory(); }
    else if (Action==TEXT("clear-targets")) SelectedTargets.Reset();
    else if (Action==TEXT("opponent"))
    { if (!Core->AdvanceHistoricalReplayOpponent(Error)) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("opponent action"),Error).ToString(); SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); }
    else if (Action==TEXT("execute"))
    {
        if (!Core->SubmitHistoricalReplayCommand(SelectedSource,SelectedSkill,SelectedTargets,Error)) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("historical action"),Error).ToString();
        else { Feedback=TEXT("The selected action resolved in this exercise."); SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); }
    }
    else if (const auto* Skill=SkillActions.Find(Action)) SelectedSkill=*Skill;
    else if (const auto* Entity=EntityActions.Find(Action))
    {
        if (Action.StartsWith(TEXT("source/"))) { SelectedSource=*Entity; SelectedSkill={}; SelectedTargets.Reset(); }
        else if (Action.StartsWith(TEXT("target/")))
        { if (SelectedTargets.Contains(*Entity)) SelectedTargets.Remove(*Entity); else SelectedTargets.Add(*Entity); }
        else if (Action.StartsWith(TEXT("resume/")))
        {
            if (!Core->ResumeHistoricalExercise(*Entity,Error)) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("saved exercise"),Error).ToString();
            else { SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); }
        }
        else if (Action.StartsWith(TEXT("remove-save/")))
        {
            ReviewedRemoval=*Entity;
        }
        else if (Action.StartsWith(TEXT("rematch/")))
        { if (!Core->PreviewCanonicalRematch(*Entity,RematchReview,Error)) { RematchReview={}; Feedback=FOGNativeUiStyle::ActionFailure(TEXT("real rematch"),Error).ToString(); } }
        else
        {
            SelectedHistory=*Entity;
            if (!Core->OpenHistoricalCombatReplay(*Entity,Action.StartsWith(TEXT("evolved/"))?EOGHistoricalTeamMode::CurrentEvolved:EOGHistoricalTeamMode::Historical,Error))
                Feedback=FOGNativeUiStyle::ActionFailure(TEXT("historical replay"),Error).ToString();
            else { SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); }
        }
    }
    bRefresh=true;
}
