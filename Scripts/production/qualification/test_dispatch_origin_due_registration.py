"""Portable source contract for publishing a Dispatch with its live deadline."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGGatheringDispatch.cpp"


class DispatchOriginDeadlineTests(unittest.TestCase):
    def test_new_dispatch_and_deadline_publish_in_one_originating_root(self):
        src = SOURCE.read_text(encoding="utf-8")
        start = src.split("::Start(", 1)[1].split("::AttachClock(", 1)[0]
        commit = start.split("if (!Store.AppendWorldEvent(Event,Error)", 1)[1]
        self.assertIn("Clock.CommitTransactionWithDueActions({Deadline.ScheduleId},ResolverKey,Fresh.RulerId,Error)",
                      commit)
        self.assertIn("return Rollback();", commit)
        self.assertNotIn("Store.CommitTransaction(", commit)
        self.assertNotIn("Clock.RegisterDueAction(", commit)

    def test_existing_attach_recovery_and_same_request_retry_are_retained(self):
        src = SOURCE.read_text(encoding="utf-8")
        start = src.split("::Start(", 1)[1].split("::AttachClock(", 1)[0]
        attach = src.split("::AttachClock(", 1)[1].split("::Resolve(", 1)[0]
        self.assertIn("return RegisterOrder(Store,Clock,Order,Error);", start)
        self.assertIn("!RegisterOrder(Store,Clock,Order,Error,false)", attach)
        replay = start.split("if (bNestedExecution)", 1)[1].split("return RegisterOrder(", 1)[0]
        self.assertIn("FindIssuedDeadline(Store, Order, Issued, Error)", replay)
        self.assertLess(replay.index("Clock.CommitNestedTransactionWithDueActions({Issued.ScheduleId},ResolverKey,Order.OwnerEntityId,Error)"),
                        replay.index("Store.CommitTransaction(Error)"))
        self.assertNotIn("Clock.StageGameplayDueAction(", src)


if __name__ == "__main__":
    unittest.main()
