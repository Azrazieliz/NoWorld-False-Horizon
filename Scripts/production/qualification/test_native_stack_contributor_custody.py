"""Portable contract and reference for cross-source native stack custody."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class StackContributorCustody(unittest.TestCase):
    def test_net_causal_ownership_stays_ordered_and_legacy_prefix_is_unattributed(self):
        def read(path):
            return (SOURCE / "Private" / path).read_text()
        runtime = read("Combat/OGTurnBattleNativeEffects.cpp")
        self.assertIn("Added=I.Stacks-PriorStacks", runtime)
        self.assertIn("Contribution.ApplicationSequence=Log.GetNextSequence()", runtime)
        self.assertIn("I.StackContributions.Add(MoveTemp(Contribution))", runtime)
        self.assertIn("I.LegacyUnattributedStacks!=0", runtime)
        self.assertIn("Contribution.SourceUnitId!=Owner", runtime)
        self.assertIn("Op.bOnlyOwnSource && !IsNativeEffectExclusivelyOwned(*D,I,Action.SourceUnitId)", runtime)
        codec = read("Combat/OGNativeCombatCheckpoint.cpp")
        self.assertIn("CrossSourceStackOwnershipVersion=10", codec)
        self.assertIn("Effect.LegacyUnattributedStacks=Effect.Stacks", codec)
        self.assertIn("Contribution.ApplicationSequence<=LastSequence", codec)
        self.assertIn("return Accounted==E.Stacks", codec)

    def test_capped_refresh_does_not_transfer_previously_owned_stacks(self):
        cap, accounted, contributions = 3, 0, []
        for source, requested in (("A", 2), ("A", 1), ("B", 2)):
            added = min(requested, cap-accounted)
            if added:
                contributions.append((source, added))
            accounted += added
        self.assertEqual(contributions, [("A", 2), ("A", 1)])
        self.assertEqual(accounted, 3)


if __name__ == "__main__":
    unittest.main()
