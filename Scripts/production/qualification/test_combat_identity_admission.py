"""Portable audit of shared encounter Identity admission (no Unreal build)."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"

class IdentityAdmissionSourceTests(unittest.TestCase):
    def test_exact_duplicates_fail_before_override_and_every_prior_form_is_compared(self):
        rules = (SRC / "OGCombatIdentityRules.cpp").read_text()
        prior = rules.index("for (const FOGCombatUnitState* Existing : SameIdentity)")
        exact = rules.index("Existing->SkillSet.CurrentForm == Unit.SkillSet.CurrentForm", prior)
        callback = rules.index("Context.Override(*Existing, Unit)", exact)
        remember = rules.index("SameIdentity.Add(&Unit)", callback)
        self.assertIn("return false;", rules[exact:callback])
        self.assertIn("return false;", rules[callback:remember])
        self.assertIn("!Unit.SkillSet.CurrentForm.IsValid()", rules[prior:callback])
        self.assertIn("SeenEntities.Contains(Unit.UnitEntityId)", rules[:prior])

    def test_turn_world_and_checkpoint_share_the_rule(self):
        for name in ("OGActionCombatAdapter.cpp", "OGTurnBattle.cpp", "OGNativeCombatCheckpoint.cpp"):
            with self.subTest(path=name):
                self.assertIn("ValidateLocalIdentityExclusivity(", (SRC / name).read_text())

if __name__ == "__main__":
    unittest.main()
