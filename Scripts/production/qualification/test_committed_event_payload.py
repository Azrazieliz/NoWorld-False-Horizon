"""Portable wiring check: committed event subscribers receive the persisted payload."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.cpp"


class CommittedEventPayloadTests(unittest.TestCase):
    def test_autocommit_and_transaction_feed_share_persisted_payload(self):
        append = SOURCE.read_text().split("::AppendWorldEvent(", 1)[1].split("::TryReadWorldEvent(", 1)[0]
        self.assertIn('PayloadJson.IsEmpty() ? TEXT("{}") : Event.PayloadJson', append)
        self.assertIn("BindText(Statement, 6, PersistedPayload)", append)
        self.assertIn("Published.PayloadJson = PersistedPayload", append)
        self.assertIn("PendingCommittedEvents.Add(MoveTemp(Published))", append)
        self.assertIn("Batch{MoveTemp(Published)}", append)
        self.assertLess(append.index("if (bSucceeded && CommittedFeed)"), append.index("Published.PayloadJson"))
