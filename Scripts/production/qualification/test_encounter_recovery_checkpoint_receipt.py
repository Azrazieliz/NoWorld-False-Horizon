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

    def test_opening_can_only_replace_a_previous_checkpoint_proven_by_its_owned_receipt(self):
        source = SOURCE.read_text()
        writer = source.split("::PersistNativeEncounter(", 1)[1].split("const auto& BattleState", 1)[0]
        self.assertIn('State!=TEXT("completed") && State!=TEXT("provider_required")', writer)
        self.assertIn('ReadEncounterRecoveryId(*Previous,TEXT("battle_id"),PreviousBattle)', writer)
        self.assertIn('ReadEncounterRecoveryId(*Previous,TEXT("receipt_id"),PreviousReceipt)', writer)
        self.assertIn("PreviousTick>Receipt.WorldTick", writer)
        self.assertIn("PreviousBattle,PreviousReceipt,PreviousTick", writer)
        self.assertIn('State==TEXT("completed")?EOGTurnBattleStatus::Completed:EOGTurnBattleStatus::Running', writer)
        self.assertIn('Previous->HasField(TEXT("opening_receipt_id"))', writer)
        self.assertIn("PreviousBattle,PreviousOpening", writer)
        self.assertIn("PreviousCommitted.WorldTick", writer)
