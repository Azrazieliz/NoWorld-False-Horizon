"""Portable exact full-restoration boundaries with no partial formula redesign."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class ExactFullHealthRestoration(unittest.TestCase):
    def test_inventory_commits_stored_maximum_directly_for_authored_full_restore(self):
        cpp = (SOURCE / "OGCombatVitalityService.cpp").read_text()
        branch = cpp.split("bool FOGCombatVitalityService::TryResolveRestoredHealth", 1)[1]
        branch = branch.split("bool FOGCombatVitalityService::CommitConsumableRestoration", 1)[0]
        self.assertIn("if (RestoreHealthBps==10000) { Out=Saved.MaximumHpAtCommit; return true; }", branch)
        self.assertLess(branch.index("RestoreHealthBps==10000"), branch.index("TryAccumulate"))
        self.assertIn("FOGLargeNumber::ScaleByBasisPoints(Saved.MaximumHpAtCommit,RestoreHealthBps)", branch)

    def test_ruler_full_restore_does_not_project_exact_maximum(self):
        cpp = (SOURCE / "OGRulerTurnCommand.cpp").read_text()
        self.assertIn("Definition.RestorationBps==10000?Unit->Stats.MaxHp", cpp)
        self.assertIn("ApplyHealingMutating(Ruler, Target, Amount", cpp)


if __name__ == "__main__":
    unittest.main()
