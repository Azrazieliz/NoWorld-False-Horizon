"""Portable native combat revision custody checks; no native execution."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"

class NativeCombatRevisionBoundaryTests(unittest.TestCase):
    def test_revision_admissions_use_one_checked_increment(self):
        for name, count in (("OGTurnBattleNativeAbilities.cpp", 2),
                            ("OGTurnBattleNativeEffects.cpp", 2),
                            ("OGWorldAbilityRuntime.cpp", 2)):
            with self.subTest(path=name):
                source = (SRC / name).read_text()
                self.assertNotIn("++NativeAbilityRevision", source)
                self.assertEqual(source.count("TryAdvanceNativeAbilityRevision("), count)
        battle = (SRC / "OGTurnBattle.cpp").read_text()
        self.assertIn("TryAdd<int64>(NativeAbilityRevision,1,Next)", battle)

    def test_failed_effect_revision_cannot_publish_candidate_or_restore_invalid_value(self):
        effect = (SRC / "OGTurnBattleNativeEffects.cpp").read_text().split(
            "FOGTurnBattle::RecordNativeEffect", 1)[1]
        self.assertLess(effect.index("bNativeAbilityRevisionFailure=true"), effect.index("Log.Append"))
        battle = (SRC / "OGTurnBattle.cpp").read_text()
        admission = battle.split("FOGTurnBattle::ValidateCombatSequenceAdmission", 1)[1].split(
            "FOGTurnBattle::CanBeginRootCombatMutation", 1)[0]
        self.assertIn("bNativeAbilityRevisionFailure", admission)
        self.assertIn("Candidate.ValidateCombatSequenceAdmission(Error)", battle)
        checkpoint = (SRC / "OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("B.NativeAbilityRevision<0", checkpoint)
        self.assertNotIn("B.NativeAbilityRevision==MAX_int64", checkpoint)

if __name__ == "__main__":
    unittest.main()
