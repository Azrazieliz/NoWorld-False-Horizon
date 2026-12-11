"""Portable wiring guard for rollback inside cross-system object transactions."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp"


class ObjectActionSavepointCustodyTests(unittest.TestCase):
    def test_external_transaction_keeps_its_own_scope_after_object_failure(self):
        text = SOURCE.read_text(encoding="utf-8")
        invoke = text.split("bool FOGObjectActionService::ApplyWithinTransaction(",1)[1]
        self.assertIn("ApplyImpl(Definition,Reviewed,Request,Tick,Already,Created,Error,true)",invoke)
        apply = invoke.split("bool FOGObjectActionService::ApplyImpl(",1)[1].split(
            "bool FOGObjectActionService::PublishOffer(",1)[0]
        self.assertIn("bRequiresCallerTransaction && !Store.IsWriteTransactionActive()",apply)
        self.assertLess(apply.index("!Store.BeginTransaction(Error)"),apply.index("Store.SetResourceBalance("))
        self.assertLess(apply.index("if (!Store.RollbackTransaction(RollbackError))"),apply.index("Store.SetResourceBalance("))
        self.assertEqual(apply.count("!Store.CommitTransaction(Error)"),2)
        self.assertNotIn("bRequiresCallerTransaction && !Store.CommitTransaction",apply)


if __name__ == "__main__":
    unittest.main()
