"""Portable canonical authored phase receipt and recovery custody contract."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class AuthoredHybridPhaseReceipt(unittest.TestCase):
    def test_exact_authorized_source_reaches_journal_without_a_fake_action(self):
        core = (SRC / "Runtime/OGGameCoreWorldCombat.cpp").read_text()
        self.assertIn("ResolveOwnedCombatPhaseEdge(Candidate,PhaseEdgeId,Target,E,&PhaseWitness)", core)
        self.assertIn("PhaseWitness.NextPhaseStartSequence=Candidate.NativePhaseStartSequence", core)
        self.assertIn("OutWitness->BossCompletionSequence=*Receipt", core)
        journal = (SRC / "Combat/OGCombatActionJournal.cpp").read_text()
        self.assertIn('Payload->SetObjectField(TEXT("phase_transition"),Proof)', journal)
        self.assertIn('SetStringField(TEXT("boss_completed_skill_sequence_exact")', journal)
        self.assertIn('(Operation==TEXT("combat.world_mode_changed"))!=bool(PhaseWitness)', journal)

    def test_recovery_checks_exact_live_installed_edge_and_retained_latest_phase_boundary(self):
        recovery = (SRC / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        for proof in ("Candidate->NativePhaseStartSequence!=NextPhase",
                      "*Latest!=Completion", "Unit.UnitEntityId==BossId", "Edge->CompletedSkillId==SkillId"):
            self.assertIn(proof, recovery)


if __name__ == "__main__":
    unittest.main()
