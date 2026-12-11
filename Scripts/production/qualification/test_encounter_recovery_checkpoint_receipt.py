"""Portable source contract for shared checkpoint/restore receipt verification."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGGameCoreEncounterRecovery.cpp"


class RecoveryCheckpointReceiptTests(unittest.TestCase):
    def test_writer_and_restore_share_latest_receipt_proof(self):
        source = SOURCE.read_text()
        writer = source.split("::PersistNativeEncounter(", 1)[1].split("::CheckpointOwnedNativeEncounter(", 1)[0]
        self.assertIn("WorldStore->IsWriteTransactionActive()", writer)
        self.assertIn("ReadVerifiedEncounterCheckpointReceipt(*WorldStore", writer)
        self.assertIn("Receipt.WorldTick,BattleState.Status", writer)
        self.assertLess(writer.index("ReadVerifiedEncounterCheckpointReceipt("), writer.index("UpsertEntity("))
        restore = source.split("::RestoreOwnedNativeEncounter(", 1)[1]
        self.assertIn("ReadVerifiedEncounterCheckpointReceipt(*WorldStore", restore)
        self.assertIn("CheckpointTick,ExpectedStatus", restore)

    def test_lifecycle_tick_and_event_tick_remain_distinct(self):
        source = SOURCE.read_text()
        proof = source.split("bool ReadVerifiedEncounterCheckpointReceipt(", 1)[1].split("bool ReadCanonicalEncounterOpening(", 1)[0]
        for required in ("Committed.PrimaryEntity!=Ruler", "Committed.RelatedEntities.Contains(BattleId)",
                         "Committed.WorldTick>CheckpointTick", "ReceiptBattle!=BattleId",
                         'TryGetNumberField(TEXT("battle_status_after")', "CommittedStatus!=static_cast<uint8>(ExpectedStatus)"):
            self.assertIn(required, proof)
        writer = source.split("::PersistNativeEncounter(", 1)[1].split("::CheckpointOwnedNativeEncounter(", 1)[0]
        self.assertIn("!Receipt.EventType.IsNone()", writer)
        self.assertIn("Receipt.PayloadJson!=Committed.PayloadJson", writer)
