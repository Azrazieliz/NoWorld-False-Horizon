"""Portable source contract for canonical due wake resolver binding and snapshots."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGCanonicalClockRuntime.cpp"


class ClockDueAuthorityTests(unittest.TestCase):
    def test_registration_checks_existing_authored_resolver_and_scope(self):
        src = SOURCE.read_text(encoding="utf-8")
        stage = src.split("::StageDueAction(", 1)[1].split("::RegisterDueAction(", 1)[0]
        self.assertIn("ValidateDueResolverBinding(Store,Schedule,Key,ScopeId,OutError)", stage)
        proof = src.split("bool ValidateDueResolverBinding(", 1)[1].split(
            "bool SameDueSchedule(", 1)[0]
        self.assertIn('HasField(TEXT("resolver_key"))', proof)
        self.assertIn('HasField(TEXT("owner_id"))', proof)
        self.assertIn("FName(*RecordedResolver)!=Key", proof)
        self.assertIn("RecordedOwner!=ScopeId", proof)

    def test_each_due_action_rereads_before_governing_or_running(self):
        src = SOURCE.read_text(encoding="utf-8")
        drain = src.split("::DrainDueActions(", 1)[1].split("::SetLocalTurnBattle(", 1)[0]
        self.assertIn("while (Processed<Policy.MaxDueActionsPerPump)", drain)
        self.assertLess(drain.index("Ready.StableSort("), drain.index("auto Entry=Ready[0];"))
        body = drain.split("auto Entry=Ready[0];", 1)[1]
        self.assertLess(body.index("Store.BeginTransaction("), body.index("Store.TryReadWorldDirectorSchedule("))
        self.assertLess(body.index("!SameDueSchedule(Current,Entry.Schedule)"),
                        body.index("Director.EvaluateOfflineCatchupGovernor("))
        self.assertLess(body.index("ValidateDueResolverBinding(Store,Current,Entry.Action.ResolverKey,Entry.Action.ScopeId,OutError)"),
                        body.index("if (!Resolver(Store,"))
        stale = body.split("!SameDueSchedule(Current,Entry.Schedule)", 1)[1].split("ValidateDueResolverBinding", 1)[0]
        self.assertIn("Store.CommitTransaction(", stale)
        self.assertIn("return true;", stale)
        self.assertNotIn("DueActions.RemoveAll", stale)


if __name__ == "__main__":
    unittest.main()
