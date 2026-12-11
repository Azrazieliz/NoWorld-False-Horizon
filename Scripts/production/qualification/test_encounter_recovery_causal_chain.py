"""Portable call-path evidence for exact accepted combat receipts at the same World tick."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class EncounterRecoveryCausalChainTests(unittest.TestCase):
    def test_actual_gamecore_writer_links_every_committed_combat_event(self):
        cpp = (SOURCE / "OGGameCoreCombatOperations.cpp").read_text()
        attach = cpp.split("::AttachCanonicalCombatEvidence(", 1)[1]
        self.assertIn('TEXT("combat_receipt_chain_version")', attach)
        self.assertIn('TEXT("previous_combat_receipt_id"),LastNativeBattleReceipt.ToString()', attach)
        self.assertIn('Event.EventType==TEXT("combat.encounter_started")', attach)
        self.assertNotIn("Receipts.IsEmpty() && Applications.IsEmpty()", attach)

    def test_modern_recovery_walks_only_actual_predecessors_and_legacy_keeps_read_compatibility(self):
        cpp = (SOURCE / "OGGameCoreEncounterRecovery.cpp").read_text()
        audit = cpp.split("bool ValidateCommittedActionHistory(", 1)[1].split("constexpr int32 MaximumRecoveryRuntimeCharacters", 1)[0]
        self.assertIn('OpeningPayload->HasField(TEXT("combat_receipt_chain_version"))', audit)
        self.assertIn("FOGWorldEvent Current=Latest", audit)
        self.assertIn("Visited.Contains(Current.EventId)", audit)
        self.assertIn('ReadEncounterRecoveryId(*Payload,TEXT("previous_combat_receipt_id"),PreviousId)', audit)
        self.assertIn("Previous.WorldTick>Current.WorldTick", audit)
        self.assertIn("Store.TryReadWorldEvent(PreviousId,bFound,Previous,Error)", audit)
        self.assertIn("return SameActions()", audit)
        self.assertIn("Store.ListWorldEventsPage(", audit)
        self.assertLess(audit.index("return SameActions()"), audit.index("Store.ListWorldEventsPage("))
