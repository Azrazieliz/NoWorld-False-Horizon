"""Portable source contract for Dispatch resolver and lifecycle receipt atomicity."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/World/OGDispatchService.cpp"


class DispatchResolutionAuthorityTests(unittest.TestCase):
    def test_reads_callback_mutations_and_both_outcomes_share_their_own_frame(self):
        src = SOURCE.read_text(encoding="utf-8").split("::ResolveDispatchWithPolicy(", 1)[1]
        self.assertLess(src.index("Store.BeginTransaction("), src.index("Store.TryReadDispatch("))
        self.assertLess(src.index("Store.BeginTransaction("), src.index("if (!Resolver("))
        self.assertIn("ON_SCOPE_EXIT", src)
        self.assertIn("if (!bCommitted)", src)
        self.assertIn("Store.RollbackTransaction(", src)
        self.assertIn("return PersistResolution(true);", src)
        self.assertIn("return PersistResolution(false);", src)
        store = src.split("auto PersistResolution", 1)[1].split("if (Resolution.bDelay)", 1)[0]
        self.assertLess(store.index("Store.UpsertDispatch("), store.index("Store.AppendWorldEvent("))
        self.assertLess(store.index("Store.AppendWorldEvent("), store.index("Store.CommitTransaction("))
        self.assertIn("Receipt.WorldTick = CurrentWorldTick;", store)
        self.assertIn("Receipt.PrimaryEntity = DispatchId;", store)
        self.assertIn("Receipt.bChronicleEligible = false;", store)


if __name__ == "__main__":
    unittest.main()
