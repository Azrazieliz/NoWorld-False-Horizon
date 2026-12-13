"""Portable exact receipt link for a committed opted-in phase transition."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class AuthoredHybridRequestReceiptLineage(unittest.TestCase):
    def test_writer_carries_guarded_sponsoring_receipt_and_original_frontier(self):
        world = (SOURCE / "Runtime/OGGameCoreWorldCombat.cpp").read_text()
        self.assertIn("PhaseWitness.RequestReceiptId=Request->Receipt", world)
        self.assertIn("PhaseWitness.RequestFirstSequence=Request->FirstSequence", world)
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        self.assertIn("W.RequestFirstSequence>W.BossCompletionSequence", journal)
        self.assertIn('TEXT("request_receipt_id")', journal)

    def test_recovery_verifies_exact_predecessor_and_accepted_source(self):
        recovery = (SOURCE / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        self.assertIn("!IsNativeBoundaryReceiptSuccessor(Ruler,BattleId,RequestedReceipt,PreviousReceipt,Error)", recovery)
        ancestry = (SOURCE / "Runtime/OGGameCoreBattlefields.cpp").read_text().split("::IsNativeBoundaryReceiptSuccessor(", 1)[1].split("::SettleNativeCombatFieldObservations(", 1)[0]
        self.assertIn("while (Current!=Sponsor)", ancestry)
        self.assertIn("Seen.Contains(Current)", ancestry)
        self.assertIn('Event.EventType!=TEXT("combat.native_fields_observed") && Event.EventType!=TEXT("combat.earned_kits_admitted")', ancestry)
        self.assertIn("Event.PrimaryEntity!=Ruler", ancestry)
        self.assertIn("!Event.RelatedEntities.Contains(Battle)", ancestry)
        self.assertIn("Event.WorldTick>LatestTick", ancestry)
        self.assertIn("Before!=After", ancestry)
        self.assertIn("ModeBefore!=ModeAfter", ancestry)
        self.assertIn("Current=FOGEntityId(Id); LatestTick=Event.WorldTick", ancestry)
        self.assertIn("TryReadWorldEvent(Sponsor,Found,Original,Error)", ancestry)
        self.assertIn("First<PreviousPhase || First>Completion", recovery)
        self.assertIn("ReadVerifiedEncounterCheckpointReceipt(*WorldStore,Ruler,BattleId,RequestedReceipt", recovery)
        self.assertIn('ParentPayload->TryGetArrayField(TEXT("world_cast_terminals"),Rows)', recovery)
        self.assertIn("Source==BossId && Skill==SkillText && Sequence==CompletionText", recovery)
        self.assertIn("Source!=BossId || Skill!=SkillText", recovery)


if __name__ == "__main__":
    unittest.main()
