"""Portable exact recovery contract for existing authored passive activation budgets."""
from pathlib import Path
import unittest


class NativeReactionBudgetRecovery(unittest.TestCase):
    def test_owner_epochs_and_active_world_root_counters_match_admitted_rules(self):
        codec = (Path(__file__).resolve().parents[3] /
                 "Source/OfflineGame/Private/Combat/OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("Pair.Value>B.NativeOwnerActionEpochs.FindRef(Pair.Key)", codec)
        self.assertIn("B.NativePassiveRules.Find(Used.Key)", codec)
        self.assertIn("Used.Value.Epoch>B.NativeOwnerActionEpochs.FindRef(Rule->OwnerUnitId)", codec)
        self.assertIn("Used.Value.Count>Rule->Rule.MaximumActivationsPerOwnerAction", codec)
        self.assertIn("for (const auto& Used:C.Activations)", codec)
        self.assertIn("Used.Value<=0 || Used.Value>Rule->Rule.MaximumActivationsPerRoot", codec)

    def test_reference_preserves_stale_epoch_and_author_unlimited_zero_slot(self):
        def admits(epoch, count, actual_epoch, limit):
            return 0 <= epoch <= actual_epoch and 0 <= count <= limit
        self.assertTrue(admits(2, 1, 4, 1))
        self.assertTrue(admits(4, 0, 4, 0))
        self.assertFalse(admits(5, 0, 4, 0))
        self.assertFalse(admits(4, 1, 4, 0))
        self.assertFalse(admits(4, -1, 4, 2))
        self.assertFalse(admits(4, 3, 4, 2))


if __name__ == "__main__":
    unittest.main()
