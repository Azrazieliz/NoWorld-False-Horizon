"""Portable contract for immutable World cast target custody at recovery."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class WorldCastHistoricalTargetCustody(unittest.TestCase):
    def test_target_identity_rule_is_shared_but_presence_is_live_only(self):
        source = (SOURCE / "OGTurnBattleNativeAbilities.cpp").read_text()
        immutable = source.split("bool FOGTurnBattle::MatchesNativeAbilityTargetIdentity", 1)[1]
        immutable, live = immutable.split("bool FOGTurnBattle::IsNativeAbilityTarget", 1)
        self.assertIn("Target.TeamIndex==Source.TeamIndex", immutable)
        self.assertIn("Definition.bIncludeSelf", immutable)
        self.assertNotIn("IsLivingFieldTarget", immutable)
        self.assertIn("MatchesNativeAbilityTargetIdentity(Source,Target,Definition)", live)
        self.assertIn("Target.IsLivingFieldTarget()", live)

    def test_recovery_rejects_impossible_declaration_and_escaped_target_lock(self):
        source = (SOURCE / "OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("Declared.Contains(Id) || !B.MatchesNativeAbilityTargetIdentity", source)
        self.assertIn("!B.MatchesNativeAbilityTargetIdentity(*Owner,*Participant,*Ability)", source)
        self.assertIn("bSingle && !C.Root.TargetUnitIds.IsEmpty() && Target!=C.Root.TargetUnitIds[0]", source)


if __name__ == "__main__":
    unittest.main()
