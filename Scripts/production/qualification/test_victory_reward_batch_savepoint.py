"""Portable wiring for atomic joined Project-independent economy awards."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGCombatRewardDefinition.cpp"


class VictoryRewardBatchSavepointTests(unittest.TestCase):
    def test_child_awards_and_context_form_one_failure_rollback_scope(self):
        text = SOURCE.read_text(encoding="utf-8").split("::ApplyCommittedVictory(",1)[1]
        self.assertIn("!Store.IsWriteTransactionActive()",text)
        self.assertIn("if (!Store.BeginTransaction(Error)) return false;",text)
        self.assertIn("if (bSavepointOpen)",text)
        self.assertIn("!Store.RollbackTransaction(RollbackError)",text)
        self.assertIn("if (!bSucceeded) Out=FOGNativeBattleOutcome()",text)
        self.assertLess(text.index("bSavepointOpen=true"),text.index("Objects.ApplyWithinTransaction("))
        write = text.index("WriteAuthoredVictoryReceipt(")
        commit = text.index("!Store.CommitTransaction(Error)")
        self.assertLess(text.index("Store.AppendWorldEvent(Award"),write)
        self.assertLess(write,commit)
        self.assertLess(commit,text.rindex("bSucceeded=true"))


if __name__ == "__main__":
    unittest.main()
