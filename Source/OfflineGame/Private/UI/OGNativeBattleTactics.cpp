#include "UI/OGNativeBattleWidget.h"
#include "UI/OGNativeUiContent.h"
#include "Combat/OGTurnBattle.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "World/OGStartingRegionPresentation.h"
#include "Blueprint/WidgetTree.h"
#include "Components/EditableTextBox.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/WrapBox.h"
#include "Engine/GameInstance.h"
#include "InputCoreTypes.h"

namespace
{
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
using EOutcome=EOGNativeConsequenceKind;
using ERelation=EOGPlayerTurnFocus;
using ESet=EOGPlayerTurnParticipantSet;

const TCHAR* OutcomeLabel(EOutcome Kind)
{
    switch (Kind)
    {
    case EOutcome::HpLost: return TEXT("HP loss");
    case EOutcome::HpRestored: return TEXT("HP restored");
    case EOutcome::BarrierAbsorbed: return TEXT("barrier absorbed damage");
    case EOutcome::BarrierGranted: return TEXT("overheal granted a barrier");
    case EOutcome::EffectApplication: return TEXT("effect applied or refreshed");
    case EOutcome::Defeat: return TEXT("defeat");
    case EOutcome::CanonicalOperation: return TEXT("recorded world operation");
    default: return TEXT("authored outcome");
    }
}
constexpr EOutcome SelectableOutcomes[]={
    EOutcome::HpLost,EOutcome::HpRestored,EOutcome::BarrierAbsorbed,EOutcome::BarrierGranted,
    EOutcome::EffectApplication,EOutcome::Defeat,EOutcome::CanonicalOperation
};
struct FGroupScope { ERelation Relation; ESet Set; const TCHAR* Name; };
constexpr FGroupScope GroupScopes[]={
    {ERelation::Ally,ESet::LivingField,TEXT("other active allies")},
    {ERelation::Ally,ESet::LivingReserves,TEXT("living allies in reserve")},
    {ERelation::Opponent,ESet::LivingField,TEXT("active opponents")},
    {ERelation::DefeatedAlly,ESet::AllPresent,TEXT("defeated allies still present")}
};
const FGroupScope* GroupScope(const FOGPlayerTurnGroupCondition& Group)
{
    for (const auto& Scope:GroupScopes)
        if (Group.Relation==Scope.Relation && Group.Participants==Scope.Set) return &Scope;
    return nullptr;
}

FOGNativeMechanicalCondition FollowCondition(const FOGContentId& Skill,EOutcome Kind,bool OnActor)
{
    FOGNativeMechanicalCondition Condition;
    auto& Node=Condition.Nodes.AddDefaulted_GetRef();
    Node.Kind=EOGNativeConditionKind::PriorCombatConsequence;
    Node.ContentId=Skill; Node.IntegerAmount=1;
    Node.Subject=OnActor?EOGNativeConditionSubject::Source:EOGNativeConditionSubject::Target;
    Node.Comparison=EOGNativeConditionComparison::AtLeast;
    Node.Consequence.Source=EOGNativeConsequenceSource::OtherAlly;
    Node.Consequence.Kind=Kind;
    Node.Consequence.bAfterSourceLastResolution=true;
    Node.Consequence.bRequireCanonicalReceipt=Kind==EOutcome::CanonicalOperation;
    return Condition;
}

// Never flatten a data-authored expression to the smaller touch grammar.
bool CanEditFollow(const FOGNativeMechanicalCondition& Condition)
{
    if (Condition.Nodes.IsEmpty()) return true;
    if (Condition.Nodes.Num()!=1) return false;
    const auto& N=Condition.Nodes[0];
    for (const auto Kind:SelectableOutcomes)
        if (N.Consequence.Kind==Kind)
            return Condition==FollowCondition(N.ContentId,Kind,N.Subject==EOGNativeConditionSubject::Source);
    return false;
}
FOGNativeMechanicalCondition GroupHpCondition(int32 Percent)
{
    FOGNativeMechanicalCondition Condition;
    if (Percent<100)
    {
        auto& Node=Condition.Nodes.AddDefaulted_GetRef();
        Node.Kind=EOGNativeConditionKind::NominalHpRatio;
        Node.Subject=EOGNativeConditionSubject::Target;
        Node.Comparison=EOGNativeConditionComparison::AtMost;
        Node.IntegerAmount=static_cast<int64>(Percent)*100;
    }
    return Condition;
}
int32 GroupHp(const FOGPlayerTurnGroupCondition& Group)
{
    if (Group.Condition.Nodes.IsEmpty()) return 100;
    const auto Amount=Group.Condition.Nodes[0].IntegerAmount;
    if (Amount<0 || Amount>=10000 || Amount%100!=0) return INDEX_NONE;
    const int32 Percent=static_cast<int32>(Amount/100);
    return Group.Condition==GroupHpCondition(Percent)?Percent:INDEX_NONE;
}
FString GroupDescription(const FOGPlayerTurnGroupCondition& Group)
{
    const auto* Scope=GroupScope(Group);
    const int32 Hp=GroupHp(Group);
    if (!Scope || Hp<0) return TEXT("Additional authored group condition");
    FString Count=Group.Maximum<0?FString::Printf(TEXT("At least %d"),Group.Minimum):
        Group.Minimum==Group.Maximum?FString::Printf(TEXT("Exactly %d"),Group.Minimum):
        FString::Printf(TEXT("%d to %d"),Group.Minimum,Group.Maximum);
    Count+=TEXT(" "); Count+=Scope->Name;
    if (Hp<100) Count+=FString::Printf(TEXT(" at ≤ %d%% HP"),Hp);
    return Count;
}
}

void UOGNativeBattleWidget::ResetTacticsEditor()
{
    TacticsPage=ETacticsPage::Library;
    TacticsBattle={}; TacticsTeamIndex=INDEX_NONE; TacticsKitRevision=-1;
    SelectedTurnPolicy.Invalidate(); DisplayedTeam.Reset(); DisplayedTactics={}; TacticsMembers.Reset();
    TacticsActor={}; TacticsAlly={}; TacticsDraft={}; TacticsGroup={};
    EditedRuleIndex=EditedGroupIndex=INDEX_NONE;
    if (!bEditingTactics) SetIsFocusable(false);
}

bool UOGNativeBattleWidget::HasCurrentTacticalView(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle) const
{
    if (!bEditingTactics || Core.IsPlayerTurnAutoEnabled() || Battle.GetState().BattleId!=TacticsBattle ||
        Battle.GetState().ExecutionMode!=EOGCombatExecutionMode::Turn || Battle.GetState().Status!=EOGTurnBattleStatus::Running ||
        TacticsKitRevision!=Battle.GetNativeAbilityRevision() || !(DisplayedTactics==Core.GetPlayerTurnTactics())) return false;
    FString Error;
    TArray<FOGEntityId> Members;
    if (!Core.ReadOwnedBattleTeam(TacticsTeamIndex,Members,Error) || Members!=DisplayedTeam) return false;
    for (const auto& Shown:TacticsMembers)
    {
        const auto* Member=Battle.GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Shown.Id;});
        if (!Member || Member->SkillSet.CurrentForm!=Shown.Version || Member->TeamIndex!=TacticsTeamIndex) return false;
        if (Shown.Commands.IsEmpty()) continue;
        FOGNativeBattleCommandSet Current;
        if (!FOGNativeBattleCommands::BuildFor(*Member,Current,Error) || Current.Commands.Num()!=Shown.Commands.Num()) return false;
        for (int32 I=0;I<Current.Commands.Num();++I)
        {
            const auto& A=Shown.Commands[I]; const auto& B=Current.Commands[I];
            if (A.Id!=B.Id || A.SkillId!=B.SkillId || A.Branch!=B.Branch || A.Mode!=B.Mode) return false;
        }
    }
    return true;
}

void UOGNativeBattleWidget::NavigateTacticsBack()
{
    switch (TacticsPage)
    {
    case ETacticsPage::Library: Activate(TEXT("screen_tactics"),INDEX_NONE); return;
    case ETacticsPage::Policy: TacticsPage=ETacticsPage::Library; break;
    case ETacticsPage::Command: TacticsPage=ETacticsPage::Member; break;
    case ETacticsPage::OutcomeSkill: TacticsPage=ETacticsPage::OtherMember; break;
    case ETacticsPage::SetupAction: TacticsPage=ETacticsPage::SetupMember; break;
    case ETacticsPage::SetupMember: TacticsPage=ETacticsPage::TeamOrder; break;
    case ETacticsPage::TeamOrder: TacticsPage=ETacticsPage::Rule; break;
    case ETacticsPage::OtherMember: TacticsPage=ETacticsPage::Outcome; break;
    case ETacticsPage::Outcome:
    case ETacticsPage::Group: TacticsPage=ETacticsPage::Rule; break;
    default:
        TacticsPage=ETacticsPage::Policy;
        TacticsDraft={}; EditedRuleIndex=INDEX_NONE; break;
    }
}

bool UOGNativeBattleWidget::TryDismissInspection()
{
    if (!IsInViewport() || !IsVisible()) return false;
    if (bEditingTactics) { Activate(TEXT("tactics_back"),INDEX_NONE); return true; }
    if (CloseAbilityDetails()) { Refresh(); return true; }
    if (bShowingRulerCommands)
    {
        bShowingRulerCommands=false; RulerCommandFocus={};
        LastActionMessage.Reset(); Signature.Reset();
        if (ActionScroll) ActionScroll->SetScrollOffset(0.f);
        Refresh();
        return true;
    }
    if (AppliedSurface==EBattleSurface::Result)
    {
        Activate(TEXT("screen_results_close"),INDEX_NONE);
        return true;
    }
    if (!InspectedBattle.IsValid()) return false;
    CloseTurnInspection();
    Signature.Reset();
    Refresh();
    return true;
}

FReply UOGNativeBattleWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key)
{
    if (Key.GetKey()==EKeys::Android_Back || Key.GetKey()==EKeys::Escape || Key.GetKey()==EKeys::Gamepad_FaceButton_Right)
    {
        if (Key.IsRepeat() || TryDismissInspection()) return FReply::Handled();
    }
    return Super::NativeOnKeyDown(Geometry,Key);
}

void UOGNativeBattleWidget::ShowTurnTactics(const FOGTurnBattle& Battle,const FOGCombatUnitState& Source,
    const UOGGameCoreSubsystem& Core,const UOGGate12RulerSessionSubsystem& Session,float Width)
{
    auto Button=[&](const FString& Text,const TCHAR* Command,int32 Index=INDEX_NONE,bool Enabled=true,
        bool Active=false,const FString& Hint=FString())
    { AddButton(Commands,Text,Hint.IsEmpty()?Text:Hint,FName(Command),Index,Enabled,Active,Width); };
    TArray<FOGEntityId> Owned; FString Error;
    if (Core.IsPlayerTurnAutoEnabled() || !Core.ReadOwnedBattleTeam(Source.TeamIndex,Owned,Error) || !Owned.Contains(Source.UnitEntityId))
    {
        ResetTacticsEditor();
        Feedback->SetText(FText::FromString(TEXT("Return to manual control of a known team to edit tactics.")));
        Button(TEXT("Back to battle"),TEXT("screen_tactics")); return;
    }
    if (TacticsBattle.IsValid() && (Battle.GetState().BattleId!=TacticsBattle || Owned!=DisplayedTeam ||
        TacticsKitRevision!=Battle.GetNativeAbilityRevision() || !(DisplayedTactics==Core.GetPlayerTurnTactics())))
    {
        ResetTacticsEditor();
        LastActionMessage=TEXT("The lineup, kit or saved library changed. Review it before editing again.");
    }
    TacticsBattle=Battle.GetState().BattleId; TacticsKitRevision=Battle.GetNativeAbilityRevision();
    TacticsTeamIndex=Source.TeamIndex; DisplayedTeam=MoveTemp(Owned);
    DisplayedTactics=Core.GetPlayerTurnTactics();
    TacticsMembers.Reset();
    for (const auto& Unit:Battle.GetState().Units)
    {
        if (!DisplayedTeam.Contains(Unit.UnitEntityId)) continue;
        auto& Member=TacticsMembers.AddDefaulted_GetRef();
        Member.Id=Unit.UnitEntityId; Member.Version=Unit.SkillSet.CurrentForm;
        Member.Label=OwnedCombatantName(Unit,Session);
        if (Unit.Presence==EOGCombatPresence::Reserve) Member.Label+=TEXT(" · reserve");
        FOGNativeBattleCommandSet Current;
        if (FOGNativeBattleCommands::BuildFor(Unit,Current,Error)) Member.Commands=MoveTemp(Current.Commands);
    }
    const auto MemberFor=[&](FOGEntityId Id)
    { return TacticsMembers.FindByPredicate([&](const auto& M){return M.Id==Id;}); };
    const auto MemberName=[&](FOGEntityId Id)->FString
    {
        const auto* Member=MemberFor(Id);
        return Member?Member->Label:FString(TEXT("Other team member"));
    };
    const auto Description=[&](const FOGPlayerTurnRule& Rule)
    {
        FString Line;
        if (Rule.Participant.IsValid()) Line+=MemberName(Rule.Participant)+TEXT(" · ");
        Line+=Rule.Label+TEXT(" · ")+TurnFocusLabel(Rule.Focus);
        if (Rule.MaximumOwnHpPercent<100) Line+=FString::Printf(TEXT(" · own HP ≤ %d%%"),Rule.MaximumOwnHpPercent);
        if (Rule.MaximumFocusHpPercent<100) Line+=FString::Printf(TEXT(" · target HP ≤ %d%%"),Rule.MaximumFocusHpPercent);
        if (!Rule.Condition.Nodes.IsEmpty() && CanEditFollow(Rule.Condition))
        {
            const auto& Node=Rule.Condition.Nodes[0];
            FString Previous=UOGNativeUiContentDefinition::LabelOr(TEXT("ability"),Node.ContentId,FText::FromString(TEXT("the saved skill"))).ToString();
            for (const auto& Member:TacticsMembers)
            {
                if (Rule.PrecedingAlly.IsValid() && Rule.PrecedingAlly!=Member.Id) continue;
                if (const auto* Skill=Member.Commands.FindByPredicate([&](const auto& C){return C.SkillId==Node.ContentId;}))
                { Previous=Skill->Label; break; }
            }
            Line+=TEXT("\nAfter ")+(Rule.PrecedingAlly.IsValid()?MemberName(Rule.PrecedingAlly):FString(TEXT("another ally")))+
                TEXT(" · ")+Previous+TEXT(" · ")+OutcomeLabel(Node.Consequence.Kind);
            Line+=Node.Subject==EOGNativeConditionSubject::Source?TEXT(" on the actor"):TEXT(" on this target");
        }
        else if (!Rule.Condition.Nodes.IsEmpty()) Line+=TEXT("\nAdditional authored condition");
        if (!Rule.Setups.IsEmpty())
            Line+=(Rule.bPreferSetups?TEXT("\nAuto prefers setups: "):FString(TEXT("\nWait for setups: ")))+
                LexToString(Rule.Setups.Num());
        for (const auto& Group:Rule.GroupConditions) Line+=TEXT("\n")+GroupDescription(Group);
        return Line;
    };
    const int32 Index=DisplayedTactics.Policies.IndexOfByPredicate([&](const auto& P){return P.Id==SelectedTurnPolicy;});
    const auto* Policy=DisplayedTactics.Policies.IsValidIndex(Index)?&DisplayedTactics.Policies[Index]:nullptr;
    if (!Policy) TacticsPage=ETacticsPage::Library;
    auto Header=[&](const FString& Title,const FString& Detail)
    {
        Heading->SetText(FText::FromString(Title));
        Feedback->SetText(FText::FromString(LastActionMessage.IsEmpty()?Detail:LastActionMessage));
    };
    const auto PercentControl=[&](const FString& Label,int32 Value,const TCHAR* Command)
    {
        // Give each stepper its own row in the same scroll view on mobile;
        // an exact 1% step is always available, not only fixed presets.
        const float PanelWidth=FMath::Max(180.f,ViewWidth*.96f-32.f);
        const float StepWidth=FMath::Clamp((PanelWidth-138.f)/4.f,48.f,92.f);
        auto* Bounds=WidgetTree->ConstructWidget<USizeBox>(); Bounds->SetWidthOverride(PanelWidth);
        auto* Row=WidgetTree->ConstructWidget<UWrapBox>();
        Row->SetExplicitWrapSize(true); Row->SetWrapSize(PanelWidth); Row->SetInnerSlotPadding(FVector2D(8,8));
        Bounds->AddChild(Row); Commands->AddChildToWrapBox(Bounds);
        const auto Step=[&](int32 Delta)
        {
            AddButton(Row,FString::Printf(TEXT("%+d"),Delta),Label,Command,Delta,
                Delta<0?Value>0:Value<100,false,StepWidth);
        };
        Step(-10); Step(-1);
        AddButton(Row,Label+(Value==100?FString(TEXT(" · any")):FString::Printf(TEXT(" ≤ %d%%"),Value)),
            TEXT("Tap to remove the HP threshold."),Command,100,true,false,FMath::Max(106.f,PanelWidth-4.f*StepWidth-32.f));
        Step(1); Step(10);
    };
    if (TacticsPage==ETacticsPage::Library)
    {
        Header(TEXT("TURN TACTICS"),TEXT("This team first, then compatible global rules. The preset ranks the remaining legal actions. Auto stays off while you edit."));
        Button(TEXT("Back to battle"),TEXT("screen_tactics"));
        Button(FString::Printf(TEXT("Preset · %s"),TurnPresetLabel(DisplayedTactics.Preset)),TEXT("tactics_preset"));
        Button(TEXT("New policy for this team"),TEXT("tactics_new_team"));
        Button(TEXT("New global policy"),TEXT("tactics_new_global"));
        for (int32 I=0;I<DisplayedTactics.Policies.Num();++I)
        {
            const auto& P=DisplayedTactics.Policies[I];
            const TCHAR* Scope=P.Team.IsEmpty()?TEXT("Global"):P.Team==DisplayedTeam?TEXT("This team"):TEXT("Other team");
            Button(FString::Printf(TEXT("%s · %s\n%d rules"),*P.Label,Scope,P.Rules.Num()),TEXT("tactics_select"),I,true,P.Id==SelectedTurnPolicy);
        }
        return;
    }
    const bool TeamPolicy=!Policy->Team.IsEmpty();
    const bool MatchesTeam=!TeamPolicy || Policy->Team==DisplayedTeam;
    Button(TacticsPage==ETacticsPage::Rule?TEXT("Discard draft"):TEXT("Back"),TEXT("tactics_back"));
    if (TacticsPage==ETacticsPage::Policy)
    {
        Header(TEXT("POLICY PRIORITIES"),MatchesTeam?TEXT("The first applicable rule takes priority. Enter a name to rename this policy."):
            TEXT("This is a different lineup. Reorder or remove existing rules, or use its team to change the kit."));
        auto* Bounds=WidgetTree->ConstructWidget<USizeBox>(); Bounds->SetWidthOverride(Width); Bounds->SetMinDesiredHeight(48.f);
        auto* Name=WidgetTree->ConstructWidget<UEditableTextBox>(); Name->SetText(FText::FromString(Policy->Label));
        Name->SetHintText(FText::FromString(TEXT("Policy name")));
        Name->OnTextCommitted.AddDynamic(this,&UOGNativeBattleWidget::CommitTurnPolicyName);
        Bounds->AddChild(Name); Commands->AddChildToWrapBox(Bounds);
        Button(TEXT("Add a rule"),TEXT("tactics_new_rule"),INDEX_NONE,MatchesTeam,true);
        const bool CanRaise=DisplayedTactics.Policies.IndexOfByPredicate([&](const auto& P){return P.Team==Policy->Team;})<Index;
        Button(TEXT("Raise policy priority"),TEXT("tactics_policy_up"),INDEX_NONE,CanRaise);
        Button(TEXT("Delete policy…"),TEXT("tactics_policy_delete"));
        if (!Policy->AdaptivePlanJson.IsEmpty())
            Button(TEXT("Includes an adaptive plan"),TEXT("tactics_info"),INDEX_NONE,false);
        for (int32 I=0;I<Policy->Rules.Num();++I)
        {
            const auto& Rule=Policy->Rules[I];
            Button(LexToString(I+1)+TEXT(". ")+Description(Rule),TEXT("tactics_edit"),I,MatchesTeam);
            Button(FString::Printf(TEXT("Raise rule %d"),I+1),TEXT("tactics_up"),I,I>0);
            Button(FString::Printf(TEXT("Remove rule %d…"),I+1),TEXT("tactics_remove"),I);
        }
        return;
    }
    if (TacticsPage==ETacticsPage::DeletePolicy || TacticsPage==ETacticsPage::DeleteRule)
    {
        const bool All=TacticsPage==ETacticsPage::DeletePolicy;
        Header(All?TEXT("DELETE THIS POLICY?"):TEXT("REMOVE THIS RULE?"),All?
            TEXT("All its rules will be removed."):TEXT("Other rules will keep their order."));
        Button(All?Policy->Label:Description(TacticsDraft),TEXT("tactics_info"),INDEX_NONE,false);
        Button(All?TEXT("Delete policy"):TEXT("Remove rule"),TEXT("tactics_confirm_remove"));
        return;
    }
    if (TacticsPage==ETacticsPage::TeamOrder)
    {
        const auto* Finisher=MemberFor(TacticsDraft.Participant);
        const auto& Steps=TacticsDraft.Setups;
        using E=EOGTeamSequenceState;
        FOGTeamSequenceReview Progress; FString Why;
        const bool Known=Battle.ReviewTeamSequence(TacticsDraft,Progress,Why);
        FString Status=TEXT("Add teammates in order. Only their latest completed skills since the finisher’s last skill count.");
        const FString Name=MemberName(Progress.Role);
        if (!Known) Status=TEXT("The current sequence cannot be verified. No setup is selected.");
        else switch (Progress.State)
        {
        case E::Inactive: break;
        case E::Ready: Status=Name+TEXT(" can follow up if the final move and its conditions are legal."); break;
        case E::Waiting: Status=TEXT("Next setup: ")+Name+TEXT(". An attempt or interruption doesn’t count."); break;
        case E::Reconsider: Status=Name+TEXT(" used a different skill or form. This step must be completed again."); break;
        case E::Absent: Status=Name+TEXT(" must return to the field before this sequence can continue."); break;
        case E::FormChanged: Status=Name+TEXT(" changed form. Restore that form or edit this sequence."); break;
        case E::KitChanged: Status=Name+TEXT(" no longer has the saved move available. Check the current kit."); break;
        case E::Held: Status=Name+TEXT(" cannot act right now. This rule is on hold."); break;
        case E::FormationLost: Status=Name+TEXT(" no longer meets the formation requirement."); break;
        }
        Header(TEXT("TEAM SEQUENCE"),Status);
        if (!Steps.IsEmpty())
        {
            Button(TacticsDraft.bPreferSetups?TEXT("Auto prefers these setups"):TEXT("Observe setups only"),
                TEXT("tactics_setup_mode"),INDEX_NONE,true,TacticsDraft.bPreferSetups,
                TEXT("Only while Auto is on. The selected branch is preferred, not forced. Any branch of the same skill counts on completion."));
            Button(FString::Printf(TEXT("%d of %d setups complete"),Progress.Completed,Steps.Num()),
                TEXT("tactics_info"),INDEX_NONE,false);
        }
        for (int32 I=0;I<Steps.Num();++I)
        {
            const auto& Setup=Steps[I];
            const auto* Member=MemberFor(Setup.Participant);
            const auto* Choice=Member?Member->Commands.FindByPredicate([&](const auto& C)
                {return C.SkillId==Setup.Skill && C.Id==Setup.Command;}):nullptr;
            const FString Title=LexToString(I+1)+TEXT(". ")+MemberName(Setup.Participant)+TEXT(" · ")+
                (Choice?Choice->Label:FString(TEXT("saved move unavailable")));
            Button(Title,TEXT("tactics_info"),INDEX_NONE,false);
            Button(Setup.bRequireAble?TEXT("Must remain able to act"):TEXT("Must stay on field"),
                TEXT("tactics_setup_able"),I);
            if (!Setup.Formation.Nodes.IsEmpty())
                Button(TEXT("Formation condition retained"),TEXT("tactics_info"),INDEX_NONE,false);
            if (I>0) Button(FString::Printf(TEXT("Move step %d earlier"),I+1),TEXT("tactics_setup_up"),I);
            Button(FString::Printf(TEXT("Remove step %d"),I+1),TEXT("tactics_setup_remove"),I);
        }
        const bool CanAdd=Finisher && Finisher->Version.IsValid() &&
            (Steps.IsEmpty() || TacticsDraft.FinisherVersion==Finisher->Version) &&
            TacticsMembers.ContainsByPredicate([&](const auto& Candidate){return Candidate.Id!=Finisher->Id &&
                Candidate.Version.IsValid() && !Candidate.Commands.IsEmpty() &&
                !Steps.ContainsByPredicate([&](const auto& Step){return Step.Participant==Candidate.Id;});});
        if (CanAdd) Button(TEXT("Add a setup…"),TEXT("tactics_setup_add"));
        Button(TEXT("Finish with ")+MemberName(TacticsDraft.Participant)+TEXT(" · ")+TacticsDraft.Label,
            TEXT("tactics_info"),INDEX_NONE,false);
        Button(TEXT("Review rule"),TEXT("tactics_back"),INDEX_NONE,true,true);
        return;
    }
    if (TacticsPage==ETacticsPage::SetupMember)
    {
        Header(TEXT("NEXT TEAMMATE"),TEXT("Choose another member of this team. Their current form is part of the order."));
        for (int32 I=0;I<TacticsMembers.Num();++I)
        {
            const auto& Member=TacticsMembers[I];
            if (Member.Id==TacticsDraft.Participant ||
                TacticsDraft.Setups.ContainsByPredicate([&](const auto& S){return S.Participant==Member.Id;})) continue;
            Button(Member.Label,TEXT("tactics_setup_member"),I,Member.Version.IsValid() && !Member.Commands.IsEmpty());
        }
        return;
    }
    if (TacticsPage==ETacticsPage::SetupAction)
    {
        const auto* Member=MemberFor(TacticsAlly);
        Header(TEXT("SETUP MOVE"),TEXT("Auto can prefer this branch. Completing any branch of this skill counts. Conditions on the final move still apply."));
        if (Member)
            for (int32 I=0;I<Member->Commands.Num();++I)
                Button(Member->Commands[I].Label,TEXT("tactics_setup_action"),I,true,false,Member->Commands[I].Hint);
        return;
    }
    if (TacticsPage==ETacticsPage::Member || TacticsPage==ETacticsPage::OtherMember)
    {
        const bool Other=TacticsPage==ETacticsPage::OtherMember;
        Header(Other?TEXT("WHO SETS IT UP?"):TEXT("WHO ACTS?"),Other?
            (TeamPolicy?TEXT("Only an outcome by the chosen teammate will count."):TEXT("Choose an ally’s skill. Any other ally may provide it in a global policy.")):
            (TeamPolicy?TEXT("You can tie the rule to this exact individual or allow any compatible kit."):TEXT("Choose a kit. Any compatible team member can use a global rule.")));
        for (int32 I=0;I<TacticsMembers.Num();++I)
        {
            const auto& Member=TacticsMembers[I];
            if (Other && Member.Id==TacticsDraft.Participant) continue;
            const bool Available=!Member.Commands.IsEmpty();
            Button(Member.Label+(Available?TEXT(""):TEXT(" · no available commands")),TEXT("tactics_member"),I,Available);
        }
        return;
    }
    if (TacticsPage==ETacticsPage::Command || TacticsPage==ETacticsPage::OutcomeSkill)
    {
        const bool Other=TacticsPage==ETacticsPage::OutcomeSkill;
        const auto* Member=MemberFor(Other?TacticsAlly:TacticsActor);
        if (!Member) { Header(TEXT("TEAM CHANGED"),TEXT("Return to the lineup.")); return; }
        Header(Member->Label,Other?TEXT("Pick the skill that must produce the chosen result. Any branch of this skill can qualify."):
            TEXT("Pick an exact action, including its branch or mode."));
        TSet<FOGContentId> Shown;
        for (int32 I=0;I<Member->Commands.Num();++I)
        {
            const auto& Command=Member->Commands[I];
            if (Other && Shown.Contains(Command.SkillId)) continue;
            Shown.Add(Command.SkillId);
            Button(Command.Label,TEXT("tactics_command"),I,true,false,Command.Hint);
        }
        return;
    }
    if (TacticsPage==ETacticsPage::Rule)
    {
        Header(EditedRuleIndex==INDEX_NONE?TEXT("NEW RULE"):TEXT("EDIT RULE"),TEXT("Conditions must all hold. Tap a threshold to clear it."));
        Button(TEXT("Save rule"),TEXT("tactics_save_rule"),INDEX_NONE,true,true);
        Button(Description(TacticsDraft),TEXT("tactics_info"),INDEX_NONE,false);
        if (TeamPolicy && TacticsActor.IsValid())
            Button(TacticsDraft.Participant.IsValid()?TEXT("Only ")+MemberName(TacticsActor):
                FString(TEXT("Any compatible actor")),TEXT("tactics_pin"),INDEX_NONE,
                TacticsActor!=TacticsDraft.PrecedingAlly && TacticsDraft.Setups.IsEmpty());
        if (TeamPolicy && TacticsDraft.Participant.IsValid() && TacticsMembers.Num()>1)
            Button(TacticsDraft.Setups.IsEmpty()?TEXT("Coordinate teammates…"):TEXT("Review team sequence…"),TEXT("tactics_team_order"));
        Button(FString::Printf(TEXT("Target · %s"),TurnFocusLabel(TacticsDraft.Focus)),TEXT("tactics_focus"));
        if (CanEditFollow(TacticsDraft.Condition))
        {
            Button(TacticsDraft.Condition.Nodes.IsEmpty()?TEXT("Follow a teammate…"):TEXT("Change follow-through…"),
                TEXT("tactics_follow"),INDEX_NONE,TacticsMembers.Num()>1);
            if (!TacticsDraft.Condition.Nodes.IsEmpty()) Button(TEXT("Clear follow-through"),TEXT("tactics_clear_follow"));
        }
        else Button(TEXT("Authored condition · retained"),TEXT("tactics_info"),INDEX_NONE,false);
        for (int32 I=0;I<TacticsDraft.GroupConditions.Num();++I)
        {
            const auto& Group=TacticsDraft.GroupConditions[I];
            Button(GroupDescription(Group),TEXT("tactics_group"),I,GroupScope(Group) && GroupHp(Group)>=0);
        }
        Button(TEXT("Add a group condition…"),TEXT("tactics_group"));
        PercentControl(TEXT("Own HP"),TacticsDraft.MaximumOwnHpPercent,TEXT("tactics_own_hp"));
        PercentControl(TEXT("Target HP"),TacticsDraft.MaximumFocusHpPercent,TEXT("tactics_focus_hp"));
        return;
    }
    if (TacticsPage==ETacticsPage::Outcome)
    {
        Header(TEXT("FOLLOW A TEAMMATE"),TEXT("Require a real result since this actor’s last completed skill. An attempt or a predicted result does not count."));
        Button(bOutcomeOnActor?TEXT("Check the actor"):TEXT("Check the chosen target"),TEXT("tactics_subject"));
        for (int32 I=0;I<static_cast<int32>(UE_ARRAY_COUNT(SelectableOutcomes));++I)
            Button(OutcomeLabel(SelectableOutcomes[I]),TEXT("tactics_outcome"),I,true,TacticsOutcome==SelectableOutcomes[I]);
        Button(TEXT("Choose teammate and skill"),TEXT("tactics_other"),INDEX_NONE,true,true);
        return;
    }
    if (TacticsPage==ETacticsPage::Group)
    {
        Header(TEXT("COUNT PARTICIPANTS"),GroupDescription(TacticsGroup));
        FString Why;
        const bool Valid=TacticsGroup.Validate(Why) && (TacticsGroup.Minimum>0 || TacticsGroup.Maximum>=0);
        Button(TEXT("Use this condition"),TEXT("tactics_use_group"),INDEX_NONE,Valid,true);
        if (EditedGroupIndex!=INDEX_NONE) Button(TEXT("Remove this condition"),TEXT("tactics_drop_group"));
        for (int32 I=0;I<static_cast<int32>(UE_ARRAY_COUNT(GroupScopes));++I)
            Button(GroupScopes[I].Name,TEXT("tactics_scope"),I,true,GroupScope(TacticsGroup)==&GroupScopes[I]);
        Button(FString::Printf(TEXT("Minimum · %d"),TacticsGroup.Minimum),TEXT("tactics_min"),0);
        Button(TEXT("Minimum −1"),TEXT("tactics_min"),-1,TacticsGroup.Minimum>0);
        Button(TEXT("Minimum +1"),TEXT("tactics_min"),1,TacticsGroup.Minimum<MAX_int32);
        Button(TacticsGroup.Maximum<0?FString(TEXT("Maximum · any")):FString::Printf(TEXT("Maximum · %d"),TacticsGroup.Maximum),TEXT("tactics_max"),0);
        Button(TEXT("Maximum −1"),TEXT("tactics_max"),-1,TacticsGroup.Maximum>0);
        Button(TEXT("Maximum +1"),TEXT("tactics_max"),1,TacticsGroup.Maximum<MAX_int32);
        if (TacticsGroup.Relation!=ERelation::DefeatedAlly)
            PercentControl(TEXT("Count at HP"),GroupHp(TacticsGroup),TEXT("tactics_group_hp"));
        if (!Valid) Feedback->SetText(FText::FromString(TEXT("Choose a minimum or a maximum, with the maximum no lower than the minimum.")));
    }
}

bool UOGNativeBattleWidget::SaveTurnTactics(const FOGPlayerTurnTactics& Replacement)
{
    if (!FOGPlayerTurnTactics::Save(DisplayedTactics,Replacement,LastActionMessage))
    { LastActionMessage=CombatFailure(LastActionMessage); return false; }
    DisplayedTactics=Replacement;
    LastActionMessage=TEXT("Tactics saved.");
    return true;
}

void UOGNativeBattleWidget::CommitTurnPolicyName(const FText& Name,ETextCommit::Type Method)
{
    if (!bEditingTactics || TacticsPage!=ETacticsPage::Policy || Method!=ETextCommit::OnEnter) return;
    auto Replacement=DisplayedTactics;
    auto* Policy=Replacement.Policies.FindByPredicate([&](const auto& Entry){return Entry.Id==SelectedTurnPolicy;});
    const FString Label=Name.ToString().TrimStartAndEnd();
    if (!Policy || Label.IsEmpty() || Policy->Label==Label) return;
    Policy->Label=Label;
    SaveTurnTactics(Replacement);
    Signature.Reset();
}

void UOGNativeBattleWidget::EditTurnTactics(FName Command,int32 Row)
{
    LastActionMessage.Reset();
    if (Command==TEXT("tactics_back")) { NavigateTacticsBack(); return; }
    auto Replacement=DisplayedTactics;
    const auto FindMember=[&](FOGEntityId Id)
    { return TacticsMembers.FindByPredicate([&](const auto& Member){return Member.Id==Id;}); };
    const auto Percent=[&](int32 Value)
    { return Row==100?100:FMath::Clamp(Value+Row,0,100); };
    if (TacticsPage==ETacticsPage::Library)
    {
        if (Command==TEXT("tactics_select") && Replacement.Policies.IsValidIndex(Row))
        { SelectedTurnPolicy=Replacement.Policies[Row].Id; TacticsPage=ETacticsPage::Policy; return; }
        if (Command==TEXT("tactics_preset"))
        {
            Replacement.Preset=Replacement.Preset==EOGPlayerTurnPreset::Recovery?EOGPlayerTurnPreset::Balanced:
                static_cast<EOGPlayerTurnPreset>(static_cast<uint8>(Replacement.Preset)+1);
            SaveTurnTactics(Replacement); return;
        }
        if (Command==TEXT("tactics_new_global") || Command==TEXT("tactics_new_team"))
        {
            const bool Team=Command==TEXT("tactics_new_team");
            if (Team && DisplayedTeam.IsEmpty()) return;
            auto& Added=Replacement.Policies.AddDefaulted_GetRef();
            Added.Id=FGuid::NewGuid();
            Added.Label=FString::Printf(TEXT("%s policy %d"),Team?TEXT("Team"):TEXT("Global"),Replacement.Policies.Num());
            if (Team) Added.Team=DisplayedTeam;
            if (SaveTurnTactics(Replacement)) { SelectedTurnPolicy=Added.Id; TacticsPage=ETacticsPage::Policy; }
        }
        return;
    }

    const int32 Index=Replacement.Policies.IndexOfByPredicate([&](const auto& P){return P.Id==SelectedTurnPolicy;});
    if (!Replacement.Policies.IsValidIndex(Index)) { TacticsPage=ETacticsPage::Library; return; }
    auto& Policy=Replacement.Policies[Index];
    const bool Team=!Policy.Team.IsEmpty();
    if (TacticsPage==ETacticsPage::DeletePolicy || TacticsPage==ETacticsPage::DeleteRule)
    {
        if (Command!=TEXT("tactics_confirm_remove")) return;
        const bool All=TacticsPage==ETacticsPage::DeletePolicy;
        if (All) Replacement.Policies.RemoveAt(Index);
        else if (Policy.Rules.IsValidIndex(EditedRuleIndex) && Policy.Rules[EditedRuleIndex]==TacticsDraft)
            Policy.Rules.RemoveAt(EditedRuleIndex);
        else return;
        if (SaveTurnTactics(Replacement))
        {
            TacticsPage=All?ETacticsPage::Library:ETacticsPage::Policy;
            if (All) SelectedTurnPolicy.Invalidate();
            EditedRuleIndex=INDEX_NONE; TacticsDraft={};
        }
        return;
    }
    if (TacticsPage==ETacticsPage::Policy)
    {
        if (Command==TEXT("tactics_policy_delete")) { TacticsPage=ETacticsPage::DeletePolicy; return; }
        if (Command==TEXT("tactics_policy_up"))
        {
            for (int32 I=Index-1;I>=0;--I) if (Replacement.Policies[I].Team==Policy.Team)
            { Replacement.Policies.Swap(I,Index); SaveTurnTactics(Replacement); return; }
            return;
        }
        if (Command==TEXT("tactics_up") && Row>0 && Policy.Rules.IsValidIndex(Row))
        { Policy.Rules.Swap(Row,Row-1); SaveTurnTactics(Replacement); return; }
        if (Command==TEXT("tactics_remove") && Policy.Rules.IsValidIndex(Row))
        { TacticsDraft=Policy.Rules[Row]; EditedRuleIndex=Row; TacticsPage=ETacticsPage::DeleteRule; return; }
        if (Team && Policy.Team!=DisplayedTeam) return;
        if (Command==TEXT("tactics_new_rule"))
        {
            TacticsDraft={}; EditedRuleIndex=INDEX_NONE; TacticsActor={};
            TacticsPage=ETacticsPage::Member; return;
        }
        if (Command==TEXT("tactics_edit") && Policy.Rules.IsValidIndex(Row))
        {
            TacticsDraft=Policy.Rules[Row]; EditedRuleIndex=Row; TacticsActor=TacticsDraft.Participant;
            if (!TacticsActor.IsValid())
                for (const auto& Member:TacticsMembers)
                    if (Member.Id!=TacticsDraft.PrecedingAlly && Member.Commands.ContainsByPredicate([&](const auto& C){return TacticsDraft.Matches(C);}))
                    { TacticsActor=Member.Id; break; }
            TacticsPage=ETacticsPage::Rule;
        }
        return;
    }
    if (Team && Policy.Team!=DisplayedTeam) return;
    if (TacticsPage==ETacticsPage::TeamOrder || TacticsPage==ETacticsPage::SetupMember ||
        TacticsPage==ETacticsPage::SetupAction)
    {
        const auto* Finisher=FindMember(TacticsDraft.Participant);
        if (!Team || !Finisher) return;
        auto& Sequence=TacticsDraft.Setups;
        if (TacticsPage==ETacticsPage::TeamOrder)
        {
            if (Command==TEXT("tactics_setup_add") && Finisher->Version.IsValid() &&
                (Sequence.IsEmpty() || TacticsDraft.FinisherVersion==Finisher->Version))
            { TacticsPage=ETacticsPage::SetupMember; return; }
            if (Command==TEXT("tactics_setup_mode") && !Sequence.IsEmpty())
            { TacticsDraft.bPreferSetups=!TacticsDraft.bPreferSetups; return; }
            if (!Sequence.IsValidIndex(Row)) return;
            if (Command==TEXT("tactics_setup_able")) Sequence[Row].bRequireAble=!Sequence[Row].bRequireAble;
            if (Command==TEXT("tactics_setup_up") && Row>0) Sequence.Swap(Row,Row-1);
            if (Command==TEXT("tactics_setup_remove"))
            {
                Sequence.RemoveAt(Row);
                if (Sequence.IsEmpty()) { TacticsDraft.FinisherVersion={}; TacticsDraft.bPreferSetups=false; }
            }
            return;
        }
        if (!Finisher->Version.IsValid() ||
            (!Sequence.IsEmpty() && TacticsDraft.FinisherVersion!=Finisher->Version)) return;
        if (TacticsPage==ETacticsPage::SetupMember)
        {
            if (Command!=TEXT("tactics_setup_member") || !TacticsMembers.IsValidIndex(Row)) return;
            const auto& Choice=TacticsMembers[Row];
            if (!Choice.Version.IsValid() || Choice.Id==Finisher->Id || Choice.Commands.IsEmpty() ||
                Sequence.ContainsByPredicate([&](const auto& Step){return Step.Participant==Choice.Id;})) return;
            TacticsAlly=Choice.Id; TacticsPage=ETacticsPage::SetupAction; return;
        }
        const auto* Member=FindMember(TacticsAlly);
        if (Command!=TEXT("tactics_setup_action") || !Member || !Member->Version.IsValid() ||
            Member->Id==Finisher->Id || !Member->Commands.IsValidIndex(Row) ||
            Sequence.ContainsByPredicate([&](const auto& Step){return Step.Participant==Member->Id;})) return;
        auto& Step=Sequence.AddDefaulted_GetRef();
        Step.Participant=Member->Id; Step.Version=Member->Version;
        Step.Skill=Member->Commands[Row].SkillId; Step.Command=Member->Commands[Row].Id;
        TacticsDraft.FinisherVersion=Finisher->Version;
        TacticsPage=ETacticsPage::TeamOrder;
        return;
    }
    if (TacticsPage==ETacticsPage::Member || TacticsPage==ETacticsPage::OtherMember)
    {
        if (Command!=TEXT("tactics_member") || !TacticsMembers.IsValidIndex(Row) || TacticsMembers[Row].Commands.IsEmpty()) return;
        if (TacticsPage==ETacticsPage::Member)
        { TacticsActor=TacticsMembers[Row].Id; TacticsPage=ETacticsPage::Command; }
        else if (TacticsMembers[Row].Id!=TacticsDraft.Participant)
        { TacticsAlly=TacticsMembers[Row].Id; TacticsPage=ETacticsPage::OutcomeSkill; }
        return;
    }
    if (TacticsPage==ETacticsPage::Command || TacticsPage==ETacticsPage::OutcomeSkill)
    {
        const bool Other=TacticsPage==ETacticsPage::OutcomeSkill;
        const auto* Member=FindMember(Other?TacticsAlly:TacticsActor);
        if (Command!=TEXT("tactics_command") || !Member || !Member->Commands.IsValidIndex(Row)) return;
        const auto& Choice=Member->Commands[Row];
        if (Other)
        {
            TacticsDraft.Condition=FollowCondition(Choice.SkillId,TacticsOutcome,bOutcomeOnActor);
            TacticsDraft.PrecedingAlly=Team?TacticsAlly:FOGEntityId();
        }
        else
        {
            TacticsDraft={};
            TacticsDraft.Skill=Choice.SkillId; TacticsDraft.Command=Choice.Id; TacticsDraft.Label=Choice.Label;
            if (Team) TacticsDraft.Participant=TacticsActor;
        }
        TacticsPage=ETacticsPage::Rule; return;
    }
    if (TacticsPage==ETacticsPage::Outcome)
    {
        if (Command==TEXT("tactics_subject")) bOutcomeOnActor=!bOutcomeOnActor;
        if (Command==TEXT("tactics_outcome") && Row>=0 && Row<static_cast<int32>(UE_ARRAY_COUNT(SelectableOutcomes))) TacticsOutcome=SelectableOutcomes[Row];
        if (Command==TEXT("tactics_other")) TacticsPage=ETacticsPage::OtherMember;
        return;
    }
    if (TacticsPage==ETacticsPage::Group)
    {
        if (Command==TEXT("tactics_scope") && Row>=0 && Row<static_cast<int32>(UE_ARRAY_COUNT(GroupScopes)))
        {
            TacticsGroup.Relation=GroupScopes[Row].Relation; TacticsGroup.Participants=GroupScopes[Row].Set;
            if (TacticsGroup.Relation==ERelation::DefeatedAlly) TacticsGroup.Condition={};
        }
        if (Command==TEXT("tactics_min"))
            TacticsGroup.Minimum=Row==0?0:static_cast<int32>(FMath::Clamp<int64>(static_cast<int64>(TacticsGroup.Minimum)+Row,0,MAX_int32));
        if (Command==TEXT("tactics_max"))
            TacticsGroup.Maximum=Row==0?-1:TacticsGroup.Maximum<0?TacticsGroup.Minimum:
                static_cast<int32>(FMath::Clamp<int64>(static_cast<int64>(TacticsGroup.Maximum)+Row,0,MAX_int32));
        if (Command==TEXT("tactics_group_hp"))
            TacticsGroup.Condition=GroupHpCondition(Percent(GroupHp(TacticsGroup)));
        if (Command==TEXT("tactics_use_group"))
        {
            if (!TacticsGroup.Validate(LastActionMessage) || (TacticsGroup.Minimum==0 && TacticsGroup.Maximum<0)) return;
            if (EditedGroupIndex==INDEX_NONE) TacticsDraft.GroupConditions.Add(TacticsGroup);
            else if (TacticsDraft.GroupConditions.IsValidIndex(EditedGroupIndex)) TacticsDraft.GroupConditions[EditedGroupIndex]=TacticsGroup;
            else return;
            TacticsPage=ETacticsPage::Rule;
        }
        if (Command==TEXT("tactics_drop_group") && TacticsDraft.GroupConditions.IsValidIndex(EditedGroupIndex))
        { TacticsDraft.GroupConditions.RemoveAt(EditedGroupIndex); TacticsPage=ETacticsPage::Rule; }
        return;
    }
    if (TacticsPage!=ETacticsPage::Rule) return;
    if (Command==TEXT("tactics_follow") && CanEditFollow(TacticsDraft.Condition))
    {
        const auto* Node=TacticsDraft.Condition.Nodes.IsEmpty()?nullptr:&TacticsDraft.Condition.Nodes[0];
        TacticsOutcome=Node?Node->Consequence.Kind:EOutcome::HpLost;
        bOutcomeOnActor=Node && Node->Subject==EOGNativeConditionSubject::Source;
        TacticsPage=ETacticsPage::Outcome;
    }
    if (Command==TEXT("tactics_clear_follow") && CanEditFollow(TacticsDraft.Condition))
    { TacticsDraft.Condition={}; TacticsDraft.PrecedingAlly={}; }
    if (Command==TEXT("tactics_team_order") && Team && TacticsDraft.Participant.IsValid())
    { TacticsPage=ETacticsPage::TeamOrder; return; }
    if (Command==TEXT("tactics_pin") && Team && TacticsDraft.Setups.IsEmpty() &&
        TacticsActor.IsValid() && TacticsActor!=TacticsDraft.PrecedingAlly)
        TacticsDraft.Participant=TacticsDraft.Participant.IsValid()?FOGEntityId():TacticsActor;
    if (Command==TEXT("tactics_own_hp")) TacticsDraft.MaximumOwnHpPercent=Percent(TacticsDraft.MaximumOwnHpPercent);
    if (Command==TEXT("tactics_focus_hp")) TacticsDraft.MaximumFocusHpPercent=Percent(TacticsDraft.MaximumFocusHpPercent);
    if (Command==TEXT("tactics_focus"))
        TacticsDraft.Focus=TacticsDraft.Focus==ERelation::DefeatedAlly?ERelation::Any:
            static_cast<ERelation>(static_cast<uint8>(TacticsDraft.Focus)+1);
    if (Command==TEXT("tactics_group"))
    {
        if (Row==INDEX_NONE) TacticsGroup={};
        else if (TacticsDraft.GroupConditions.IsValidIndex(Row) && GroupScope(TacticsDraft.GroupConditions[Row]) &&
            GroupHp(TacticsDraft.GroupConditions[Row])>=0) TacticsGroup=TacticsDraft.GroupConditions[Row];
        else return;
        EditedGroupIndex=Row; TacticsPage=ETacticsPage::Group;
    }
    if (Command!=TEXT("tactics_save_rule")) return;
    FString Error;
    if (!TacticsDraft.ValidateConditions(Error)) { LastActionMessage=CombatFailure(Error); return; }
    for (int32 I=0;I<Policy.Rules.Num();++I)
    {
        if (I==EditedRuleIndex) continue;
        auto Existing=Policy.Rules[I]; Existing.Label=TacticsDraft.Label;
        if (Existing==TacticsDraft)
        { LastActionMessage=TEXT("That action already has the same conditions in this policy."); return; }
    }
    if (EditedRuleIndex==INDEX_NONE) Policy.Rules.Add(TacticsDraft);
    else if (Policy.Rules.IsValidIndex(EditedRuleIndex)) Policy.Rules[EditedRuleIndex]=TacticsDraft;
    else return;
    if (SaveTurnTactics(Replacement))
    { TacticsDraft={}; TacticsPage=ETacticsPage::Policy; EditedRuleIndex=INDEX_NONE; }
}
