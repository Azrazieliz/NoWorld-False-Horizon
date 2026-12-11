"""Portable source guard for observation-backed exact enemy intent."""
from pathlib import Path
import unittest

COMBAT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class CombatIntentWitnessTests(unittest.TestCase):
    def test_exact_intent_and_first_confirmation_use_durable_receipt(self):
        text = (COMBAT / "OGCombatIntentKnowledge.cpp").read_text(encoding="utf-8")
        proof, remainder = text.split("bool CheckObservedMoveReceipt(", 1)[1].split(
            "bool OGCombatIntentKnowledge::RecordObservedAction(", 1)
        for condition in ("Store.TryReadWorldEvent(Fact.SourceEventId", "Receipt.PrimaryEntity!=Ruler",
                          "Receipt.WorldTick!=Fact.UpdatedWorldTick", "Receipt.RelatedEntities.Contains(Fact.SourceEntityId)",
                          'TEXT("combat.turn_action_resolved")', "WitnessBranch==Move.Branch", "WitnessMode==Move.Mode",
                          "ReadMoveScope(*Payload,Source", "ReceiptSkill!=Skill.ToString()"):
            self.assertIn(condition, proof)
        write, display = remainder.split("FString OGCombatIntentKnowledge::ReadKnownIntent(", 1)
        self.assertIn("CheckObservedMoveReceipt(", write)
        self.assertIn("CheckObservedMoveReceipt(", display)
        self.assertLess(display.index("!bProven"), display.index("BuildFor(Source"))

    def test_new_journal_retains_source_scope_without_rejecting_historical_record_shape(self):
        witness = (COMBAT / "OGCombatIntentKnowledge.cpp").read_text(encoding="utf-8")
        journal = (COMBAT / "OGCombatActionJournal.cpp").read_text(encoding="utf-8")
        for key in ("source_identity_id", "source_version_id"):
            self.assertIn(f'SetStringField(TEXT("{key}")', journal)
            self.assertIn(f'HasField(TEXT("{key}")', witness)
        self.assertIn("bHasNewScope", witness)


if __name__ == "__main__":
    unittest.main()
