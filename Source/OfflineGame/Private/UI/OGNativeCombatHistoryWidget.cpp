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
    SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); DisplayedExercise={}; ReviewedAction={};
    RematchReview={}; ReviewedRemoval={}; bCommittedRematch=bRefresh=false; Feedback.Reset();
    BoundDestination=static_cast<uint8>(Session->CurrentDestination); FocusedHistory=FocusBattle;
    CloseRecord(); bViewingSaves=false; SavedBefore={}; SavedBack.Reset(); ReadLatest(); Rebuild(); SetKeyboardFocus();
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
        else { Core->CloseHistoricalCombatReplay(); SelectedSource={}; if (bViewingSaves) ReadLatest(); else ReadHistory(); }
    }
    else if (Record.Battle.IsValid()) PreviousRecord();
    else if (bViewingSaves && !SavedBack.IsEmpty()) PreviousPage();
    else if (bViewingSaves) { bViewingSaves=false; ReadHistory(); }
    else if (FocusedHistory.IsValid()) { FocusedHistory={}; ReadLatest(); }
    else if (!HistoryBack.IsEmpty()) PreviousPage();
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
    Histories.Reset(); SavedExercises.Reset(); HistoryNext={}; SavedNext={};
    FString Error;
    if (!Resolve(Error)) { Feedback=FOGNativeUiStyle::ActionFailure(TEXT("combat history"),Error).ToString(); return; }
    constexpr int32 PageSize=12; // viewport window, never a battle or storage limit
    if (bViewingSaves)
    {
        if (!Core->ReadSavedHistoricalExercisesPage(SavedBefore,PageSize,SavedExercises,SavedNext,Error))
        { Feedback=FOGNativeUiStyle::ActionFailure(TEXT("saved exercises"),Error).ToString(); return; }
        TSet<FOGEntityId> LookedUp;
        for (const auto& Saved:SavedExercises)
        {
            if ((FocusedHistory.IsValid() && FocusedHistory!=Saved.HistoricalBattleId) ||
                LookedUp.Contains(Saved.HistoricalBattleId)) continue;
            LookedUp.Add(Saved.HistoricalBattleId);
            FOGCombatHistoryView Original; FString Why;
            // A local file may outlive its World backup. It does not disclose
            // an encounter absent from this Ruler's retained canonical history.
            if (Core->ReadCombatHistoryEntry(Saved.HistoricalBattleId,Original,Why))
                Histories.Add(MoveTemp(Original));
        }
        return;
    }
    if (FocusedHistory.IsValid())
    {
        FOGCombatHistoryView Entry;
        if (Core->ReadCombatHistoryEntry(FocusedHistory,Entry,Error)) Histories.Add(MoveTemp(Entry));
        else Feedback=FOGNativeUiStyle::ActionFailure(TEXT("recorded encounter"),Error).ToString();
    }
    else if (!Core->ReadCombatHistoryPage(HistoryBefore,PageSize,Histories,HistoryNext,Error))
        Feedback=FOGNativeUiStyle::ActionFailure(TEXT("combat history"),Error).ToString();
}
void UOGNativeCombatHistoryWidget::ReadLatest()
{
    if (bViewingSaves) { SavedBefore={}; SavedBack.Reset(); }
    else { HistoryBefore={}; HistoryBack.Reset(); }
    ReadHistory();
}
void UOGNativeCombatHistoryWidget::PreviousPage()
{
    if (bViewingSaves && !SavedBack.IsEmpty()) SavedBefore=SavedBack.Pop(EAllowShrinking::No);
    else if (!bViewingSaves && !HistoryBack.IsEmpty()) HistoryBefore=HistoryBack.Pop(EAllowShrinking::No);
    ReadHistory();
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
    const auto& Team=Replay.GetHistory().OriginalTeam; const int32 Index=Team.IndexOfByKey(Unit.UnitEntityId);
    if (Index!=INDEX_NONE)
    {
        FOGNativeUiLabel Label;
        const FString Name=UOGNativeUiContentDefinition::FindLabel(TEXT("identity"),Unit.IdentityId,Label)
            ?Label.Label.ToString():TEXT("Ally");
        return FString::Printf(TEXT("%s · %d"),*Name,Index+1);
    }
    // Historical simulation state is not an observation of the opposing kit.
    // Number visible noncontrolled participants, not undisclosed reserve slots.
    const auto& Units=Replay.GetBattle()->GetState().Units;
    const bool Ally=Units.ContainsByPredicate([&](const auto& Row)
    { return Row.TeamIndex==Unit.TeamIndex && Team.Contains(Row.UnitEntityId); });
    int32 Number=0;
    for (const auto& Row:Units)
    {
        if (!Team.Contains(Row.UnitEntityId) && Row.Presence!=EOGCombatPresence::Reserve &&
            Row.Presence!=EOGCombatPresence::Removed) ++Number;
        if (Row.UnitEntityId==Unit.UnitEntityId) break;
    }
    return FString::Printf(Ally?TEXT("Allied participant %d"):TEXT("Opponent %d"),Number);
}
void UOGNativeCombatHistoryWidget::Rebuild()
{
    if (!Body) return;
    ++ViewGeneration; Body->ClearChildren(); EntityActions.Reset(); SkillActions.Reset();
    ReviewedAction={}; DisplayedExercise={}; DisplayedSequence=INDEX_NONE;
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
        if (const auto* Row=SavedExercises.FindByPredicate([&](const auto& Saved){return Saved.SessionId==ReviewedRemoval;}))
            Text(FString::Printf(TEXT("Saved %s UTC · %lld action(s)"),*Row->SavedAtUtc.ToString(TEXT("%Y-%m-%d %H:%M:%S")),Row->ActionCount));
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
    if (Record.Battle.IsValid()) { BuildRecord(); return; }
    if (bViewingSaves) { BuildSavedExercises(); return; }
    Button(TEXT("LATEST ENCOUNTERS"),TEXT("refresh"));
    Button(FocusedHistory.IsValid()?TEXT("SAVED EXERCISES FOR THIS BATTLE"):TEXT("BROWSE SAVED EXERCISES"),TEXT("show-saves"));
    if (FocusedHistory.IsValid()) Button(TEXT("ALL COMBAT HISTORY"),TEXT("all-history"));
    if (!HistoryBack.IsEmpty()) Button(TEXT("NEWER ENCOUNTERS"),TEXT("newer"));
    if (Histories.IsEmpty() && !FocusedHistory.IsValid() && Feedback.IsEmpty())
        Text(TEXT("No combat history is available on this page. Recorded encounters will appear here as you play."));
    int32 Shown=0;
    for (int32 I=0;I<Histories.Num();++I)
    {
        const auto& History=Histories[I]; FOGNativeUiLabel Label;
        if (FocusedHistory.IsValid() && FocusedHistory!=History.BattleId) continue;
        ++Shown;
        const FString Name=UOGNativeUiContentDefinition::FindLabel(TEXT("encounter"),History.EncounterId,Label)?Label.Label.ToString():TEXT("Recorded encounter");
        Text(Name,true); Text(FString::Printf(TEXT("%d original team member(s) · %s"),History.OriginalTeam.Num(),History.bCompleted?TEXT("Concluded"):TEXT("In progress")));
        Text(History.Availability.ToString());
        const FString Historic=TEXT("historical/")+LexToString(I),Evolved=TEXT("evolved/")+LexToString(I);
        const FString Recap=TEXT("record/")+LexToString(I); EntityActions.Add(Recap,History.BattleId);
        const FString Rematch=TEXT("rematch/")+LexToString(I); EntityActions.Add(Rematch,History.BattleId);
        EntityActions.Add(Historic,History.BattleId); EntityActions.Add(Evolved,History.BattleId);
        Button(TEXT("REVIEW ORIGINAL OUTCOME"),Recap,History.bCompleted);
        Button(TEXT("PLAY HISTORICAL TEAM"),Historic,History.bReplayAvailable);
        Button(TEXT("PLAY CURRENT EVOLVED TEAM"),Evolved,History.bReplayAvailable);
        Button(TEXT("REVIEW REAL REMATCH"),Rematch,History.bCompleted);
    }
    if (!Shown && FocusedHistory.IsValid()) Text(TEXT("The selected contest's history is not available in this World."));
    if (HistoryNext.EventId.IsValid()) Button(TEXT("OLDER ENCOUNTERS"),TEXT("older"));
    Text(TEXT("Real rematches are available when the encounter's conditions permit another meeting. Current participants, costs, danger and rewards remain real."));
}
bool UOGNativeCombatHistoryWidget::ReadRecord(const FOGEntityId& Battle,const FOGCombatRecordCursor& Before)
{
    FOGCombatRecordPage Page; FString Error;
    if (!Core->ReadCombatHistoryRecordPage(Battle,Before,24,Page,Error))
    { Feedback=FOGNativeUiStyle::ActionFailure(TEXT("original battle record"),Error).ToString(); return false; }
    RecordBefore=Before; Record=MoveTemp(Page); return true;
}
void UOGNativeCombatHistoryWidget::PreviousRecord()
{
    if (RecordBack.IsEmpty()) { CloseRecord(); return; }
    const auto Before=RecordBack.Last();
    if (ReadRecord(Record.Battle,Before)) RecordBack.Pop(EAllowShrinking::No);
}
void UOGNativeCombatHistoryWidget::CloseRecord()
{ Record={}; RecordBefore={}; RecordBack.Reset(); }
void UOGNativeCombatHistoryWidget::BuildRecord()
{
    FOGNativeUiLabel Label;
    Text(TEXT("ORIGINAL BATTLE · READ ONLY"),true);
    if (UOGNativeUiContentDefinition::FindLabel(TEXT("encounter"),Record.Encounter,Label)) Text(Label.Label.ToString(),true);
    Button(TEXT("RETURN TO ENCOUNTERS"),TEXT("close-record"));
    switch (Record.Outcome)
    {
    case EOGCombatRecordOutcome::OriginalSide: Text(TEXT("Only your original side remained in contention."),true); break;
    case EOGCombatRecordOutcome::OtherSide: Text(TEXT("Only another side remained in contention."),true); break;
    case EOGCombatRecordOutcome::NoSide: Text(TEXT("No side remained in contention."),true); break;
    case EOGCombatRecordOutcome::SeveralSides: Text(TEXT("Several sides remained in contention at the conclusion."),true); break;
    default: Text(TEXT("The encounter concluded."),true); break;
    }
    Text(TEXT("This is the actual encounter, not an exercise. Reviewing it does not change your World or award anything."));
    if (Record.bReviewingTeam)
    {
        Text(TEXT("YOUR ORIGINAL TEAM"),true);
        Text(TEXT("Actual HP lost or restored. Over time is separate from direct damage. A reserve seat alone does not earn a result."));
        if (!RecordBack.IsEmpty()) Button(TEXT("BACK"),TEXT("later-record"));
        if (Record.Contributions.IsEmpty()) Text(TEXT("No individual totals were recorded for these team members."));
        for (const auto& Entry:Record.Contributions)
        {
            Text(Entry.bRuler?FString(TEXT("You")):FString::Printf(TEXT("Team member %d"),Entry.OriginalSeat+1),true);
            Text(TEXT("Direct  ")+FOGUiNumberFormatter::Format(Entry.DirectDamage,true,false)+
                TEXT("   ·   Over time  ")+FOGUiNumberFormatter::Format(Entry.PeriodicDamage,true,false)+
                TEXT("   ·   Healing  ")+FOGUiNumberFormatter::Format(Entry.Healing,true,false));
        }
        if (Record.Older.HasMore()) Button(TEXT("MORE TEAM MEMBERS"),TEXT("earlier-record"));
        return;
    }
    if (Record.TeamReview.HasMore()) Button(TEXT("TEAM CONTRIBUTIONS"),TEXT("team-record"));
    if (Record.bLinked)
        Text(TEXT("Most recent first. Only recorded moments available to you appear here. HP changes are for the acting member of your team."));
    else Text(TEXT("This earlier record retains the conclusion but not an exact sequence of earlier decisions."));
    if (!RecordBack.IsEmpty()) Button(TEXT("LATER MOMENTS"),TEXT("later-record"));
    if (Record.Moments.IsEmpty()) Text(TEXT("There are no visible moments in this part of the encounter."));
    for (const auto& Moment:Record.Moments)
    {
        FString Line;
        if (Moment.bConclusion) Line=TEXT("Conclusion · ");
        if (Moment.OrdinaryTurn>0) Line+=FString::Printf(TEXT("Turn %lld · "),Moment.OrdinaryTurn);
        switch (Moment.Kind)
        {
        case EOGCombatRecordMoment::Opening: Line+=TEXT("Encounter opened"); break;
        case EOGCombatRecordMoment::RulerCommand: Line+=TEXT("Ruler command resolved"); break;
        case EOGCombatRecordMoment::OtherTurn: Line+=TEXT("Turn resolved"); break;
        case EOGCombatRecordMoment::WorldConclusion: Line+=TEXT("World encounter settled"); break;
        case EOGCombatRecordMoment::PersonalTurn:
        case EOGCombatRecordMoment::AutomaticTurn:
            Line+=Moment.Kind==EOGCombatRecordMoment::PersonalTurn?TEXT("Manual · "):TEXT("Auto · ");
            Line+=FString::Printf(TEXT("Team member %d"),Moment.OriginalSeat+1);
            if (UOGNativeUiContentDefinition::FindLabel(TEXT("skill"),Moment.PersonalSkill,Label))
                Line+=TEXT(" · ")+Label.Label.ToString();
            if (Moment.bPersonalHpChanged)
                Line+=TEXT(" · HP ")+FOGUiNumberFormatter::Format(Moment.HpBefore,true,true)+
                    TEXT(" → ")+FOGUiNumberFormatter::Format(Moment.HpAfter,true,true);
            break;
        }
        Text(Line);
    }
    if (Record.Older.HasMore()) Button(TEXT("EARLIER MOMENTS"),TEXT("earlier-record"));
}
void UOGNativeCombatHistoryWidget::BuildSavedExercises()
{
    Text(FocusedHistory.IsValid()?TEXT("SAVES FOR THIS BATTLE"):TEXT("SAVED EXERCISES"),true);
    Text(TEXT("Exercises keep their own progress and team state. Removing an exercise leaves the World and its original history intact."));
    Button(TEXT("RETURN TO ENCOUNTERS"),TEXT("show-history"));
    Button(TEXT("LATEST SAVES"),TEXT("refresh"));
    if (!SavedBack.IsEmpty()) Button(TEXT("NEWER SAVES"),TEXT("newer"));
    int32 Shown=0;
    for (int32 I=0;I<SavedExercises.Num();++I)
    {
        const auto& Saved=SavedExercises[I];
        const auto* Original=Histories.FindByPredicate([&](const auto& Row){return Row.BattleId==Saved.HistoricalBattleId;});
        if (!Original || Original->EncounterId!=Saved.EncounterId || Original->RulerId!=Saved.RulerId ||
            !Original->bCompleted || Saved.PreparedWorldTick<Original->EndedWorldTick ||
            Saved.PreparedWorldTick>Core->GetCanonicalWorldTick() || Saved.CheckpointHash.IsEmpty()) continue;
        ++Shown; FOGNativeUiLabel Label;
        Text(UOGNativeUiContentDefinition::FindLabel(TEXT("encounter"),Original->EncounterId,Label)?Label.Label.ToString():TEXT("Recorded encounter"),true);
        Text(Saved.Mode==EOGHistoricalTeamMode::Historical?TEXT("Historical team"):TEXT("Evolved team at the start of this exercise"));
        Text(FString::Printf(TEXT("%s UTC · %lld action(s) · %s"),*Saved.SavedAtUtc.ToString(TEXT("%Y-%m-%d %H:%M:%S")),
            Saved.ActionCount,Saved.bCompleted?TEXT("Concluded"):TEXT("In progress")));
        const FString Resume=TEXT("resume/")+LexToString(I),Remove=TEXT("remove-save/")+LexToString(I);
        EntityActions.Add(Resume,Saved.SessionId); EntityActions.Add(Remove,Saved.SessionId);
        Button(Saved.bCompleted?TEXT("REVIEW EXERCISE OUTCOME"):TEXT("CONTINUE EXERCISE"),Resume,Original->bReplayAvailable);
        Button(TEXT("REMOVE SAVED EXERCISE"),Remove);
    }
    if (!Shown && Feedback.IsEmpty()) Text(TEXT("No matching exercise is available on this page of local saves."));
    if (SavedNext.Session.IsValid()) Button(TEXT("OLDER SAVES"),TEXT("older"));
}
void UOGNativeCombatHistoryWidget::BuildExercise(const FOGHistoricalCombatReplay& Replay)
{
    const auto& Battle=*Replay.GetBattle(); const auto& State=Battle.GetState();
    DisplayedExercise=Replay.GetSessionId(); DisplayedSequence=Battle.GetLog().GetNextSequence();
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
    const int32 Acting=State.Status==EOGTurnBattleStatus::Running?Battle.SelectNextActingUnitIndex():INDEX_NONE;
    const auto* Source=State.Units.IsValidIndex(Acting) && Replay.GetHistory().OriginalTeam.Contains(State.Units[Acting].UnitEntityId)
        ?&State.Units[Acting]:nullptr;
    if (!Source || Source->UnitEntityId!=SelectedSource)
    { SelectedSource=Source?Source->UnitEntityId:FOGEntityId(); SelectedSkill={}; SelectedTargets.Reset(); }
    if (State.Units.IsValidIndex(Acting))
    {
        const auto& Actor=State.Units[Acting]; Text(TEXT("Next action: ")+UnitName(Actor,Replay),true);
        if (!Source) Button(TEXT("RESOLVE NEXT ACTION"),TEXT("opponent"));
    }
    const auto* Selected=Source && SelectedSkill.IsValid()?Battle.ReadNativeAbilityDefinition(*Source,SelectedSkill):nullptr;
    const bool Field=Selected && (Selected->Targets==EOGNativeAbilityTargets::AllEnemies || Selected->Targets==EOGNativeAbilityTargets::AllAllies);
    for (int32 I=0;I<State.Units.Num();++I)
    {
        const auto& Unit=State.Units[I]; const bool Owned=Replay.GetHistory().OriginalTeam.Contains(Unit.UnitEntityId);
        if (!Owned && (Unit.Presence==EOGCombatPresence::Reserve || Unit.Presence==EOGCombatPresence::Removed)) continue;
        const FString Presence=Unit.Presence==EOGCombatPresence::Reserve?TEXT("Reserve"):Unit.Presence==EOGCombatPresence::Active?TEXT("Active"):
            Unit.Presence==EOGCombatPresence::Defeated?TEXT("Defeated"):TEXT("Withdrawn");
        FString Line=UnitName(Unit,Replay)+TEXT(" · ")+Presence+TEXT(" · HP ");
        Line+=Owned?FOGUiNumberFormatter::Format(Unit.CurrentHp,true,true)+TEXT(" / ")+
            FOGUiNumberFormatter::Format(Unit.Stats.MaxHp,true,true):TEXT("Unknown");
        Text(Line);
        if (Selected && Selected->Targets!=EOGNativeAbilityTargets::Self && Unit.Presence!=EOGCombatPresence::Removed)
        {
            FOGHistoricalActionReview Choice; FString Why;
            if (!Replay.Preview(SelectedSource,SelectedSkill,{Unit.UnitEntityId},Choice,Why)) continue;
            const FString Target=TEXT("target/")+LexToString(I); EntityActions.Add(Target,Unit.UnitEntityId);
            const FString Prefix=SelectedTargets.Contains(Unit.UnitEntityId)?TEXT("CLEAR FOCUS · "):Field?TEXT("CENTER ON · "):TEXT("TARGET · ");
            Button(Prefix+UnitName(Unit,Replay),Target);
        }
    }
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
    if (!Selected) { Text(TEXT("Choose an ability to review its costs and available recipients.")); return; }
    if (Field) Text(TEXT("Every eligible participant is included. Choose a center above to change the primary recipient."));
    else if (Selected->Targets==EOGNativeAbilityTargets::Self) Text(TEXT("Applies to the acting participant."));
    else Text(Selected->Targets==EOGNativeAbilityTargets::SingleAlly?TEXT("Choose one eligible ally above."):TEXT("Choose one eligible opponent above."));
    for (const auto& Cost:Selected->ResourceCosts)
    {
        const auto* Meter=Source->BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==Cost.ResourceId;});
        if (Meter) Text(FString::Printf(TEXT("Cost · %lld %s"),Cost.Amount,*Meter->DisplayName.ToString()));
    }
    if (!Selected->SourceNonlethalHpCost.IsZero())
        Text(TEXT("HP cost · ")+FOGUiNumberFormatter::Format(Selected->SourceNonlethalHpCost,true,true)+TEXT(" · must leave you alive"));
    if (Selected->CooldownOwnerActions>0)
        Text(FString::Printf(TEXT("Cooldown · %d intervening actions by this participant"),Selected->CooldownOwnerActions));
    const bool Ready=Replay.Preview(SelectedSource,SelectedSkill,SelectedTargets,ReviewedAction,Error);
    if (!Ready) Text(TEXT("Unavailable with the current targets, timing or resources."));
    else
    {
        TArray<FString> Names;
        for (const auto& Id:ReviewedAction.Action.TargetUnitIds)
            if (const auto* Unit=State.Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Id;}))
                Names.Add(UnitName(*Unit,Replay));
        Text(TEXT("Recipients in order · ")+FString::Join(Names,TEXT(", ")));
    }
    Button(TEXT("EXECUTE SELECTED ACTION"),TEXT("execute"),Ready);
    if (!SelectedTargets.IsEmpty()) Button(TEXT("CLEAR FOCUS"),TEXT("clear-targets"));
}
void UOGNativeCombatHistoryWidget::Invoke(const FString& Action,uint64 Generation)
{
    if (bBusy || bRefresh || Generation!=ViewGeneration) return;
    if (Action==TEXT("close")) { Close(); return; }
    FString Error; if (!Resolve(Error)) { Release(); return; }
    TGuardValue<bool> Guard(bBusy,true); Feedback.Reset();
    if (DisplayedExercise.IsValid())
    {
        const auto* Replay=Core->GetHistoricalCombatReplay();
        if (!Replay || !Replay->GetBattle() || DisplayedExercise!=Replay->GetSessionId() ||
            Replay->GetBattle()->GetLog().GetNextSequence()!=DisplayedSequence)
        {
            SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); bRefresh=bResetScroll=true;
            Feedback=TEXT("The exercise changed. Review the current turn again."); return;
        }
    }
    bResetScroll=!Action.StartsWith(TEXT("skill/")) &&
        !Action.StartsWith(TEXT("target/")) && !Action.StartsWith(TEXT("source/")) && Action!=TEXT("clear-targets");
    if (Action==TEXT("refresh")) ReadLatest();
    else if (Action==TEXT("close-record")) CloseRecord();
    else if (Action==TEXT("later-record") && Record.Battle.IsValid()) PreviousRecord();
    else if (Action==TEXT("team-record") && Record.Battle.IsValid() && Record.TeamReview.HasMore())
    {
        const auto Prior=RecordBefore;
        if (ReadRecord(Record.Battle,Record.TeamReview)) RecordBack.Add(Prior);
    }
    else if (Action==TEXT("earlier-record") && Record.Battle.IsValid() && Record.Older.HasMore())
    {
        const auto Prior=RecordBefore;
        if (ReadRecord(Record.Battle,Record.Older)) RecordBack.Add(Prior);
    }
    else if (Action==TEXT("all-history")) { FocusedHistory={}; ReadLatest(); }
    else if (Action==TEXT("show-saves")) { bViewingSaves=true; ReadLatest(); }
    else if (Action==TEXT("show-history")) { bViewingSaves=false; ReadHistory(); }
    else if (Action==TEXT("newer")) PreviousPage();
    else if (Action==TEXT("older") && bViewingSaves && SavedNext.Session.IsValid())
    { SavedBack.Add(SavedBefore); SavedBefore=SavedNext; ReadHistory(); }
    else if (Action==TEXT("older") && !bViewingSaves && HistoryNext.EventId.IsValid())
    { HistoryBack.Add(HistoryBefore); HistoryBefore=HistoryNext; ReadHistory(); }
    else if (Action==TEXT("cancel-rematch")) RematchReview={};
    else if (Action==TEXT("keep-save")) ReviewedRemoval={};
    else if (Action==TEXT("confirm-remove") && ReviewedRemoval.IsValid())
    {
        const auto Saved=ReviewedRemoval; ReviewedRemoval={};
        const auto* Row=SavedExercises.FindByPredicate([&](const auto& View){return View.SessionId==Saved;});
        if (!Row || Row->CheckpointHash.IsEmpty()) Feedback=TEXT("Review the current saved exercise again.");
        else if (!Core->RemoveSavedHistoricalExercise(Saved,Error,Row->CheckpointHash)) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("saved exercise"),Error).ToString();
        else Feedback=TEXT("The saved exercise was removed. Its original World history is preserved.");
        ReadHistory();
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
    else if (Action==TEXT("history"))
    {
        Core->CloseHistoricalCombatReplay(); SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset();
        if (bViewingSaves) ReadLatest(); else ReadHistory();
    }
    else if (Action==TEXT("clear-targets")) SelectedTargets.Reset();
    else if (Action==TEXT("opponent"))
    { if (!Core->AdvanceHistoricalReplayOpponent(Error)) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("opponent action"),Error).ToString(); SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); }
    else if (Action==TEXT("execute"))
    {
        if (!Core->SubmitHistoricalReplayReview(ReviewedAction,Error)) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("historical action"),Error).ToString();
        else { Feedback=TEXT("The selected action resolved in this exercise."); SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); }
    }
    else if (const auto* Skill=SkillActions.Find(Action))
    { if (SelectedSkill!=*Skill) SelectedTargets.Reset(); SelectedSkill=*Skill; }
    else if (const auto* Entity=EntityActions.Find(Action))
    {
        if (Action.StartsWith(TEXT("target/")))
        { const bool Clear=SelectedTargets.Contains(*Entity); SelectedTargets.Reset(); if (!Clear) SelectedTargets.Add(*Entity); }
        else if (Action.StartsWith(TEXT("resume/")))
        {
            const auto* Row=SavedExercises.FindByPredicate([&](const auto& View){return View.SessionId==*Entity;});
            if (!Row || Row->CheckpointHash.IsEmpty()) Feedback=TEXT("Review the current saved exercise again.");
            else if (!Core->ResumeHistoricalExercise(*Entity,Error,Row->CheckpointHash)) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("saved exercise"),Error).ToString();
            else { SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); }
        }
        else if (Action.StartsWith(TEXT("remove-save/")))
        {
            ReviewedRemoval=*Entity;
        }
        else if (Action.StartsWith(TEXT("record/"))) { CloseRecord(); ReadRecord(*Entity,{}); }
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
