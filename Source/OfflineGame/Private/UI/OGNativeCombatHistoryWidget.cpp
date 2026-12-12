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
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"

void UOGCombatHistoryActionButton::Invoke() { if (Panel) Panel->Invoke(Action,Generation); }

void UOGNativeCombatHistoryWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized(); SetIsFocusable(true);
    auto* Safe=WidgetTree->ConstructWidget<USafeZone>(); WidgetTree->RootWidget=Safe;
    auto* Canvas=WidgetTree->ConstructWidget<UCanvasPanel>(); Safe->AddChild(Canvas);
    auto* Scrim=WidgetTree->ConstructWidget<UBorder>(); Scrim->SetBrushColor(FLinearColor(.008f,.009f,.018f,.97f));
    auto* Slot=Canvas->AddChildToCanvas(Scrim); Slot->SetAnchors(FAnchors(0,0,1,1)); Slot->SetOffsets(FMargin(0));
    auto* Scroll=WidgetTree->ConstructWidget<UScrollBox>(); Body=WidgetTree->ConstructWidget<UVerticalBox>(); Scroll->AddChild(Body);
    auto* Padding=WidgetTree->ConstructWidget<UBorder>(); Padding->SetBrushColor(FLinearColor::Transparent); Padding->SetPadding(FMargin(20)); Padding->AddChild(Scroll);
    auto* Frame=FOGNativeUiStyle::Surface(*WidgetTree,Padding,EOGNativeSurface::Panel);
    Slot=Canvas->AddChildToCanvas(Frame); Slot->SetAnchors(FAnchors(.04f,.035f,.96f,.965f)); Slot->SetOffsets(FMargin(0));
}
void UOGNativeCombatHistoryWidget::NativeConstruct()
{
    Super::NativeConstruct(); Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::Release);
}
void UOGNativeCombatHistoryWidget::NativeDestruct()
{
    ++ViewGeneration;
    if (Core.IsValid()) { Core->OnCanonicalRuntimeReleasing.RemoveAll(this); Core->CloseHistoricalCombatReplay(); }
    Super::NativeDestruct();
}
void UOGNativeCombatHistoryWidget::Open()
{
    Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    BoundStore=Core.IsValid()?Core->GetWorldStore():nullptr; FOGCanonicalReadStamp Stamp;
    if (!BoundStore || !Session || !Session->IsBoundToStoredRuler() || !BoundStore->TryGetCanonicalReadStamp(Stamp)) { Release(); return; }
    Owner=Session->BoundRulerId; DatabaseEpoch=Stamp.DatabaseEpoch; ReadHistory(); Rebuild(); SetKeyboardFocus();
}
bool UOGNativeCombatHistoryWidget::Resolve(FString& Error) const
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    FOGCanonicalReadStamp Stamp;
    if (!Core.IsValid() || !Core->IsCoreReady() || !BoundStore || Core->GetWorldStore()!=BoundStore ||
        !BoundStore->TryGetCanonicalReadStamp(Stamp) || Stamp.DatabaseEpoch!=DatabaseEpoch || !Session ||
        !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=Owner || Session->CurrentDestination!=EOGRulerPrimaryDestination::Records)
    { Error=TEXT("Return to the records of your current World to open combat history."); return false; }
    return true;
}
void UOGNativeCombatHistoryWidget::Release()
{ ++ViewGeneration; BoundStore=nullptr; DatabaseEpoch=0; Owner={}; Close(); }
void UOGNativeCombatHistoryWidget::Close()
{ if (Core.IsValid()) Core->CloseHistoricalCombatReplay(); RemoveFromParent(); }
void UOGNativeCombatHistoryWidget::NativeTick(const FGeometry& Geometry,float DeltaSeconds)
{
    Super::NativeTick(Geometry,DeltaSeconds); FString Error;
    if (!Resolve(Error)) { Release(); return; }
    if (bRefresh && !bBusy) { bRefresh=false; Rebuild(); }
}
FReply UOGNativeCombatHistoryWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key)
{
    if (Key.GetKey()==EKeys::Escape || Key.GetKey()==EKeys::Android_Back || Key.GetKey()==EKeys::Gamepad_FaceButton_Right)
    { Close(); return FReply::Handled(); }
    return Super::NativeOnKeyDown(Geometry,Key);
}
void UOGNativeCombatHistoryWidget::ReadHistory()
{
    FString Error;
    if (!Resolve(Error) || !Core->ReadCombatHistory(Histories,Error)) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("combat history"),Error).ToString();
}
void UOGNativeCombatHistoryWidget::Text(const FString& Value,bool Heading)
{
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Value));
    FOGNativeUiStyle::StyleText(*Label,Heading?EOGNativeTextRole::Heading:EOGNativeTextRole::Body);
    Body->AddChildToVerticalBox(Label)->SetPadding(FMargin(0,6));
}
void UOGNativeCombatHistoryWidget::Button(const FString& Caption,const FString& Action,bool Enabled)
{
    auto* Control=WidgetTree->ConstructWidget<UOGCombatHistoryActionButton>(); Control->Panel=this; Control->Action=Action; Control->Generation=ViewGeneration;
    FOGNativeUiStyle::SkinButton(*Control); Control->SetIsEnabled(Enabled && !bBusy);
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Caption));
    FOGNativeUiStyle::StyleText(*Label,EOGNativeTextRole::Body,true); Label->SetJustification(ETextJustify::Center);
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
    Text(TEXT("COMBAT HISTORY"),true); Text(TEXT("Revisit a completed battle with its historical team or with those same individuals as they are now. These exercises do not change the World or grant canonical rewards."));
    Button(TEXT("CLOSE"),TEXT("close")); if (!Feedback.IsEmpty()) Text(Feedback);
    if (bCommittedRematch)
    {
        Text(TEXT("REAL ENCOUNTER SAVED"),true); Text(TEXT("The canonical rematch has begun. Return to the World to continue it."));
        Button(TEXT("ENTER WORLD"),TEXT("enter-rematch-world")); return;
    }
    if (RematchReview.HistoricalBattleId.IsValid())
    {
        Text(TEXT("CANONICAL REMATCH"),true); if (!RematchReview.DisplayName.IsEmpty()) Text(RematchReview.DisplayName.ToString());
        Text(TEXT("This is a real World encounter with the actual current participants. Injury, defeat, death, expenditure and legitimate rewards have canonical consequences."));
        for (const auto& Cost:RematchReview.Costs)
        {
            FOGNativeUiLabel Label; const FString Name=UOGNativeUiContentDefinition::FindLabel(TEXT("resource"),Cost.ResourceId,Label)?Label.Label.ToString():TEXT("Entry resource");
            Text(Name+TEXT(" · ")+LexToString(Cost.Amount));
        }
        if (!RematchReview.UnavailableReason.IsEmpty()) Text(RematchReview.UnavailableReason);
        Button(TEXT("ENTER REAL REMATCH"),TEXT("confirm-rematch"),RematchReview.bAvailable);
        Button(TEXT("RETURN TO COMBAT HISTORY"),TEXT("cancel-rematch")); return;
    }
    if (const auto* Replay=Core.IsValid()?Core->GetHistoricalCombatReplay():nullptr; Replay && Replay->GetBattle())
    { BuildExercise(*Replay); return; }
    Button(TEXT("REFRESH HISTORY"),TEXT("refresh"));
    if (Histories.IsEmpty()) Text(TEXT("No retained native combat history is available yet. Completed encounters will appear here as you play."));
    for (int32 I=0;I<FMath::Min(HistoryLimit,Histories.Num());++I)
    {
        const auto& History=Histories[I]; FOGNativeUiLabel Label;
        const FString Name=UOGNativeUiContentDefinition::FindLabel(TEXT("encounter"),History.EncounterId,Label)?Label.Label.ToString():TEXT("Recorded encounter");
        Text(Name,true); Text(FString::Printf(TEXT("World time %lld · %d original team member(s) · %s"),History.StartedWorldTick,History.OriginalTeam.Num(),History.bCompleted?TEXT("Concluded"):TEXT("In progress")));
        Text(History.Availability.ToString());
        const FString Historic=TEXT("historical/")+LexToString(I),Evolved=TEXT("evolved/")+LexToString(I);
        const FString Rematch=TEXT("rematch/")+LexToString(I); EntityActions.Add(Rematch,History.BattleId);
        EntityActions.Add(Historic,History.BattleId); EntityActions.Add(Evolved,History.BattleId);
        Button(TEXT("PLAY HISTORICAL TEAM"),Historic,History.bReplayAvailable);
        Button(TEXT("PLAY CURRENT EVOLVED TEAM"),Evolved,History.bReplayAvailable);
        Button(TEXT("REVIEW CANONICAL REMATCH"),Rematch,History.bCompleted);
    }
    if (HistoryLimit<Histories.Num()) Button(TEXT("OLDER ENCOUNTERS"),TEXT("more"));
    Text(TEXT("Canonical rematches take place through their legitimate World encounter. Current participants, costs, danger and rewards remain real."));
}
void UOGNativeCombatHistoryWidget::BuildExercise(const FOGHistoricalCombatReplay& Replay)
{
    const auto& Battle=*Replay.GetBattle(); const auto& State=Battle.GetState();
    Text(Replay.GetMode()==EOGHistoricalTeamMode::Historical?TEXT("HISTORICAL TEAM"):TEXT("CURRENT EVOLVED TEAM"),true);
    Text(TEXT("Noncanonical exercise · your choices may produce another outcome.")); Button(TEXT("RETURN TO COMBAT HISTORY"),TEXT("history"));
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
    const FString Effects=Battle.DescribeNativeEffects(Source->UnitEntityId); if (!Effects.IsEmpty()) Text(Effects);
    TArray<FOGNativeBattleCommand> Commands; FString Error;
    if (!Replay.ListCommands(SelectedSource,Commands,Error)) { Text(Error); return; }
    for (int32 I=0;I<Commands.Num();++I)
    {
        const auto& Command=Commands[I]; FOGNativeUiLabel Label;
        const FString Name=UOGNativeUiContentDefinition::FindLabel(TEXT("skill"),Command.SkillId,Label)?Label.Label.ToString():FString::Printf(TEXT("Ability %d"),I+1);
        const FString Action=TEXT("skill/")+LexToString(I); SkillActions.Add(Action,Command.SkillId);
        Button((SelectedSkill==Command.SkillId?TEXT("SELECTED · "):TEXT("SELECT · "))+Name,Action);
    }
    FOGResolvedCombatAction Action; const bool Ready=SelectedAction(Replay,Action,Error);
    if (!Ready) Text(Error); else Text(FString::Printf(TEXT("Ready · %d resolved recipient(s)."),Action.TargetUnitIds.Num()));
    Button(TEXT("EXECUTE SELECTED ACTION"),TEXT("execute"),Ready); Button(TEXT("CLEAR TARGETS"),TEXT("clear-targets"));
}
void UOGNativeCombatHistoryWidget::Invoke(const FString& Action,uint64 Generation)
{
    if (bBusy || Generation!=ViewGeneration) return;
    if (Action==TEXT("close")) { Close(); return; }
    FString Error; if (!Resolve(Error)) { Release(); return; }
    TGuardValue<bool> Guard(bBusy,true); Feedback.Reset();
    if (Action==TEXT("refresh")) ReadHistory();
    else if (Action==TEXT("cancel-rematch")) RematchReview={};
    else if (Action==TEXT("confirm-rematch"))
    {
        if (!Core->StartCanonicalRematch(RematchReview.HistoricalBattleId,RematchReview.ConfirmationToken,Error)) Feedback=Error;
        else
        {
            bCommittedRematch=true; RematchReview={};
            auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
            if (Session && Session->EnterWorld(Error)) { Close(); return; }
            Feedback=TEXT("The real rematch is saved. World presentation is waiting: ")+Error;
        }
    }
    else if (Action==TEXT("enter-rematch-world"))
    {
        auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
        if (Session && Session->EnterWorld(Error)) { Close(); return; }
        Feedback=Error;
    }
    else if (Action==TEXT("more") && HistoryLimit<=MAX_int32-20) HistoryLimit+=20;
    else if (Action==TEXT("history")) { Core->CloseHistoricalCombatReplay(); SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); ReadHistory(); }
    else if (Action==TEXT("clear-targets")) SelectedTargets.Reset();
    else if (Action==TEXT("opponent"))
    { if (!Core->AdvanceHistoricalReplayOpponent(Error)) Feedback=Error; SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); }
    else if (Action==TEXT("execute"))
    {
        if (!Core->SubmitHistoricalReplayCommand(SelectedSource,SelectedSkill,SelectedTargets,Error)) Feedback=Error;
        else { Feedback=TEXT("The selected action resolved in this exercise."); SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); }
    }
    else if (const auto* Skill=SkillActions.Find(Action)) SelectedSkill=*Skill;
    else if (const auto* Entity=EntityActions.Find(Action))
    {
        if (Action.StartsWith(TEXT("source/"))) { SelectedSource=*Entity; SelectedSkill={}; SelectedTargets.Reset(); }
        else if (Action.StartsWith(TEXT("target/")))
        { if (SelectedTargets.Contains(*Entity)) SelectedTargets.Remove(*Entity); else SelectedTargets.Add(*Entity); }
        else if (Action.StartsWith(TEXT("rematch/")))
        { if (!Core->PreviewCanonicalRematch(*Entity,RematchReview,Error)) { RematchReview={}; Feedback=Error; } }
        else
        {
            SelectedHistory=*Entity;
            if (!Core->OpenHistoricalCombatReplay(*Entity,Action.StartsWith(TEXT("evolved/"))?EOGHistoricalTeamMode::CurrentEvolved:EOGHistoricalTeamMode::Historical,Error))
                Feedback=Error;
            else { SelectedSource={}; SelectedSkill={}; SelectedTargets.Reset(); }
        }
    }
    bRefresh=true;
}
