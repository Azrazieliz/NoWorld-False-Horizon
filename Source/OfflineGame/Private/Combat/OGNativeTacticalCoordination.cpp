#include "Combat/OGTurnBattle.h"
#include "Combat/OGPlayerTurnTactics.h"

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
    if ((!CommittedSkill.IsEmpty() && !CommittedSkill.IsValid()) || MinimumOtherAllyCommitments<0 ||
        MaximumOtherAllyCommitments< -1 || (MaximumOtherAllyCommitments>=0 && MinimumOtherAllyCommitments>MaximumOtherAllyCommitments))
    { Error=TEXT("Tactical coordination requires exact optional skill identity and valid commitment counts."); return false; }
    if (!Condition.Validate(Error)) return false;
    for (const auto& Group:GroupConditions) if (!Group.Validate(Error)) return false;
    return true;
}

bool FOGTurnBattle::EvaluateNativeTacticalRuleConditions(const FOGPlayerTurnRule& Rule,const FOGCombatUnitState& Source,
    const FOGCombatUnitState& Focus,bool& Match,FString& Error) const
{
    Match=false;
    if (!Rule.ValidateConditions(Error) || !EvaluateNativeMechanicalCondition(Rule.Condition,Source,Focus,Match,Error)) return false;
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
        int32 Committed=0;
        for (const auto& Pair:WorldCasts)
        {
            const auto& Cast=Pair.Value;
            const auto* Ally=FindUnit(Cast.Root.SourceUnitId);
            if (!Ally || Ally->UnitEntityId==Source.UnitEntityId || Ally->TeamIndex!=Source.TeamIndex || !Ally->IsAlive() ||
                !Cast.Root.TargetUnitIds.Contains(Focus.UnitEntityId) ||
                (Rule.CommittedSkill.IsValid() && Cast.Root.SkillId!=Rule.CommittedSkill)) continue;
            ++Committed;
        }
        Match=Committed>=Rule.MinimumOtherAllyCommitments &&
            (Rule.MaximumOtherAllyCommitments<0 || Committed<=Rule.MaximumOtherAllyCommitments);
    }
    return true;
}
