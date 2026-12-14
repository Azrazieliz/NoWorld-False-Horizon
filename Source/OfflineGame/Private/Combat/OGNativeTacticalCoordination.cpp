#include "Combat/OGTurnBattle.h"
#include "Combat/OGPlayerTurnTactics.h"
#include "Combat/OGNativeBattleCommands.h"

bool FOGPlayerTurnGroupCondition::Validate(FString& Error) const
{
    if (static_cast<uint8>(Relation)>static_cast<uint8>(EOGPlayerTurnFocus::DefeatedAlly) ||
        static_cast<uint8>(Participants)>static_cast<uint8>(EOGPlayerTurnParticipantSet::AllPresent) ||
        Minimum<0 || Maximum< -1 || (Maximum>=0 && Minimum>Maximum))
    { Error=TEXT("Tactical participant counts require a valid actual scope and ordered limits."); return false; }
    return Condition.Validate(Error);
}
bool FOGPlayerTurnRule::ValidateConditions(FString& Error) const
{
    if (static_cast<uint8>(CommitmentScope)>static_cast<uint8>(EOGPlayerTurnCommitmentScope::CastsAndIndependentDeliveries) ||
        (!CommittedSkill.IsEmpty() && !CommittedSkill.IsValid()) || MinimumOtherAllyCommitments<0 ||
        MaximumOtherAllyCommitments< -1 || (MaximumOtherAllyCommitments>=0 && MinimumOtherAllyCommitments>MaximumOtherAllyCommitments))
    { Error=TEXT("Tactical coordination requires exact optional skill identity and valid commitment counts."); return false; }
    if (!Condition.Validate(Error)) return false;
    if (Setups.IsEmpty()?(!FinisherVersion.IsEmpty() || bPreferSetups):(!Participant.IsValid() || !FinisherVersion.IsValid()))
    { Error=TEXT("A team sequence needs the exact finishing teammate and form."); return false; }
    TSet<FOGEntityId> Roles;
    for (const auto& Step:Setups)
    {
        if (!Step.Participant.IsValid() || Step.Participant==Participant || Roles.Contains(Step.Participant) ||
            !Step.Skill.IsValid() || !Step.Version.IsValid() || Step.Command.IsNone())
        { Error=TEXT("Each setup needs a different teammate and a specific command from their current form."); return false; }
        if (!Step.Formation.Validate(Error)) return false;
        Roles.Add(Step.Participant);
    }
    if (PrecedingAlly.IsValid() && (PrecedingAlly==Participant ||
        !Condition.Nodes.ContainsByPredicate([](const FOGNativeConditionNode& Node)
        { return Node.Kind==EOGNativeConditionKind::PriorCombatConsequence &&
            Node.Consequence.Source==EOGNativeConsequenceSource::OtherAlly; })))
    { Error=TEXT("A named teammate requires a genuine other-ally outcome condition."); return false; }
    for (const auto& Group:GroupConditions) if (!Group.Validate(Error)) return false;
    return true;
}

bool FOGTurnBattle::ReviewTeamSequence(const FOGPlayerTurnRule& Rule,FOGTeamSequenceReview& Out,FString& Error) const
{
    using E=EOGTeamSequenceState;
    Out={}; Error.Reset();
    if (!Rule.ValidateConditions(Error)) return false;
    if (Rule.Setups.IsEmpty() || State.Status!=EOGTurnBattleStatus::Running) return true;
    const auto* Finisher=FindUnit(Rule.Participant);
    const auto Blocked=[&](E Reason,const FOGEntityId& Participant)
    { Out.State=Reason; Out.Role=Participant; return true; };
    if (!Finisher || !Finisher->IsLivingFieldTarget()) return Blocked(E::Absent,Rule.Participant);
    if (Finisher->SkillSet.CurrentForm!=Rule.FinisherVersion) return Blocked(E::FormChanged,Rule.Participant);
    // A real kit may have changed without changing form. Never set up a
    // command that no longer exists, or try to obtain it from another actor.
    const auto Owns=[&](const FOGCombatUnitState& Member,const FOGContentId& Skill,FName Command)
    {
        FOGNativeBattleCommandSet Current; FString Why;
        return FOGNativeBattleCommands::BuildFor(Member,Current,Why) &&
            Current.Commands.ContainsByPredicate([&](const auto& C){return C.SkillId==Skill && C.Id==Command;}) &&
            HasNativeActionExecutor(Member,Skill,Why);
    };
    if (!Owns(*Finisher,Rule.Skill,Rule.Command)) return Blocked(E::KitChanged,Rule.Participant);
    const int64 End=Log.GetNextSequence();
    if (NativePhaseStartSequence<0 || NativePhaseStartSequence>End)
    { Error=TEXT("The current combat phase has no retained beginning."); return false; }
    const auto Latest=[&](const FOGEntityId& Id,int64& Sequence,FOGContentId& Skill)
    {
        Sequence=-1; Skill={};
        TSet<int64> Seen;
        if (const auto* History=NativeCompletedSkills.Find(Id))
            for (const auto& Entry:*History)
            {
                if (!Entry.Key.IsValid() || Entry.Value<0 || Entry.Value>=End || Seen.Contains(Entry.Value))
                { Error=TEXT("The team's last completed skill cannot be established."); return false; }
                Seen.Add(Entry.Value);
                if (Entry.Value>Sequence) { Sequence=Entry.Value; Skill=Entry.Key; }
            }
        return true;
    };
    int64 Boundary=-1; FOGContentId Last;
    if (!Latest(Rule.Participant,Boundary,Last)) return false;
    Boundary=FMath::Max(Boundary,NativePhaseStartSequence-1);
    // Reconstruct from actual completions on every decision. An intervening
    // action by a named member invalidates that link and everything after it.
    // Another participant is never advanced, reserved or billed by this read.
    for (const auto& Step:Rule.Setups)
    {
        const auto* Member=FindUnit(Step.Participant);
        if (!Member || Member->TeamIndex!=Finisher->TeamIndex || !Member->IsLivingFieldTarget())
            return Blocked(E::Absent,Step.Participant);
        if (Member->SkillSet.CurrentForm!=Step.Version) return Blocked(E::FormChanged,Step.Participant);
        if (!Owns(*Member,Step.Skill,Step.Command)) return Blocked(E::KitChanged,Step.Participant);
        if (Step.bRequireAble && !Member->CanAct()) return Blocked(E::Held,Step.Participant);
        if (!Step.Formation.Nodes.IsEmpty())
        {
            bool Pass=false;
            if (!EvaluateNativeMechanicalCondition(Step.Formation,*Member,*Finisher,Pass,Error)) return false;
            if (!Pass) return Blocked(E::FormationLost,Step.Participant);
        }
        // Check the whole formation above even after the first missing link.
        if (Out.WantsSetup()) continue;
        int64 Sequence=-1; FOGContentId Skill;
        if (!Latest(Step.Participant,Sequence,Skill)) return false;
        if (Sequence<=Boundary || Skill!=Step.Skill || NativeCompletionVersions.FindRef(Sequence)!=Step.Version)
        {
            Out.State=Sequence>Boundary?E::Reconsider:E::Waiting;
            Out.Role=Step.Participant;
            continue;
        }
        ++Out.Completed; Boundary=Sequence;
    }
    if (!Out.WantsSetup()) { Out.State=E::Ready; Out.Role=Rule.Participant; }
    return true;
}

bool FOGTurnBattle::EvaluateNativeTacticalRuleConditions(const FOGPlayerTurnRule& Rule,const FOGCombatUnitState& Source,
    const FOGCombatUnitState& Focus,bool& Match,FString& Error) const
{
    Match=false;
    if (Rule.Participant.IsValid() && Rule.Participant!=Source.UnitEntityId) return true;
    if (!Rule.ValidateConditions(Error)) return false;
    if (!Rule.Setups.IsEmpty())
    {
        FOGTeamSequenceReview Progress;
        if (!ReviewTeamSequence(Rule,Progress,Error)) return false;
        if (Progress.State!=EOGTeamSequenceState::Ready) return true;
    }
    if (Rule.PrecedingAlly.IsValid())
    {
        const auto* Ally=FindUnit(Rule.PrecedingAlly);
        if (!Ally || Ally->UnitEntityId==Source.UnitEntityId || Ally->TeamIndex!=Source.TeamIndex) return true;
    }
    if (!EvaluateNativeMechanicalCondition(Rule.Condition,Source,Focus,Match,Error,
        Rule.PrecedingAlly.IsValid()?&Rule.PrecedingAlly:nullptr)) return false;
    if (!Match) return true;
    for (const auto& Group:Rule.GroupConditions)
    {
        int32 Count=0;
        for (const auto& Unit:State.Units)
        {
            const bool Same=Unit.UnitEntityId==Source.UnitEntityId;
            const bool Ally=Unit.TeamIndex==Source.TeamIndex;
            const bool Relation=Group.Relation==EOGPlayerTurnFocus::Any ||
                (Group.Relation==EOGPlayerTurnFocus::Self && Same) ||
                (Group.Relation==EOGPlayerTurnFocus::Ally && Ally && !Same && Unit.IsAlive()) ||
                (Group.Relation==EOGPlayerTurnFocus::Opponent && !Ally && Unit.IsAlive()) ||
                (Group.Relation==EOGPlayerTurnFocus::DefeatedAlly && Ally && !Unit.IsAlive() && Unit.Presence==EOGCombatPresence::Defeated);
            if (!Relation) continue;
            bool InScope=false;
            switch (Group.Participants)
            {
            case EOGPlayerTurnParticipantSet::LivingField: InScope=Unit.IsLivingFieldTarget(); break;
            case EOGPlayerTurnParticipantSet::LivingReserves: InScope=Unit.IsAlive() && Unit.Presence==EOGCombatPresence::Reserve; break;
            case EOGPlayerTurnParticipantSet::DefeatWindow: InScope=PendingDefeatedUnitIds.Contains(Unit.UnitEntityId); break;
            case EOGPlayerTurnParticipantSet::AllPresent: InScope=Unit.Presence!=EOGCombatPresence::Removed; break;
            }
            if (!InScope) continue;
            bool Pass=false;
            if (!EvaluateNativeMechanicalCondition(Group.Condition,Source,Unit,Pass,Error)) return false;
            if (Pass) ++Count;
        }
        if (Count<Group.Minimum || (Group.Maximum>=0 && Count>Group.Maximum)) { Match=false; return true; }
    }
    if (Rule.MinimumOtherAllyCommitments>0 || Rule.MaximumOtherAllyCommitments>=0)
    {
        TSet<FOGEntityId> Commitments;
        if (Rule.CommitmentScope!=EOGPlayerTurnCommitmentScope::IndependentDeliveries)
        for (const auto& Pair:WorldCasts)
        {
            const auto& Cast=Pair.Value;
            const auto* Ally=FindUnit(Cast.Root.SourceUnitId);
            if (!Ally || Ally->UnitEntityId==Source.UnitEntityId || Ally->TeamIndex!=Source.TeamIndex || !Ally->IsAlive() ||
                !Cast.Root.TargetUnitIds.Contains(Focus.UnitEntityId) ||
                (Rule.CommittedSkill.IsValid() && Cast.Root.SkillId!=Rule.CommittedSkill)) continue;
            Commitments.Add(Cast.Root.ActionId);
        }
        if (Rule.CommitmentScope!=EOGPlayerTurnCommitmentScope::ActiveCasts)
        for (const auto& Pair:WorldProjectiles)
        {
            const auto& Projectile=Pair.Value;
            // A reflected packet no longer commits its controller to the
            // original action's locked target. Never invent a tactical promise.
            if (!Projectile.OwnershipTransfers.IsEmpty()) continue;
            const auto* Cast=FindWorldDeliveryCast(Projectile.CastId);
            const auto* Ally=FindUnit(Projectile.SourceUnitId);
            if (!Cast || !Ally || Ally->UnitEntityId==Source.UnitEntityId || Ally->TeamIndex!=Source.TeamIndex ||
                !Cast->Root.TargetUnitIds.Contains(Focus.UnitEntityId) ||
                (Rule.CommittedSkill.IsValid() && Cast->Root.SkillId!=Rule.CommittedSkill)) continue;
            // An authored accepted-launch delivery can survive its source.
            // The canonical flight lifecycle owns that authority; current
            // source animation, form or death cannot erase its commitment.
            Commitments.Add(Projectile.CastId);
        }
        const int32 Committed=Commitments.Num();
        Match=Committed>=Rule.MinimumOtherAllyCommitments &&
            (Rule.MaximumOtherAllyCommitments<0 || Committed<=Rule.MaximumOtherAllyCommitments);
    }
    return true;
}
