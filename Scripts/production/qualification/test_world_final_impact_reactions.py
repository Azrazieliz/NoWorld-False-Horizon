"""Portable contract for identical causal World impact order at the cast endpoint."""
from pathlib import Path
import unittest


class WorldFinalImpactReactions(unittest.TestCase):
    def test_finishing_impact_drains_contact_reactions_before_terminal_receipt(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGWorldAbilityRuntime.cpp").read_text()
        branch = cpp.split("Cast.CompletedSteps.Add(StepIndex);", 1)[1].split(
            "bool FOGTurnBattle::CompleteWorldOwnerAction", 1)[0]
        self.assertLess(branch.index("ResolveNativeReactions(Error,&Cast.Activations)"),
                        branch.index("Candidate.FinishWorldAbility(Id,Error)"))
        self.assertIn("Candidate.WorldCasts.Find(Id)", branch)
        self.assertIn("!ActingSource || !ActingSource->CanAct()", branch)
        self.assertIn("Candidate.CancelWorldAbilityMutating(Id,Error)", branch)
        self.assertEqual(branch.count("CommitCombatCandidate"), 1)


if __name__ == "__main__":
    unittest.main()
