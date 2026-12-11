"""Portable contract: a latest phase-change receipt is a settled exact boundary."""
from pathlib import Path
import unittest


SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class HybridPhaseRecoveryFrontier(unittest.TestCase):
    def test_exact_writer_and_recovery_frontier(self):
        writer = (SOURCE / "Combat/OGWorldAbilityRuntime.cpp").read_text()
        self.assertIn("NativePhaseStartSequence=Log.GetNextSequence();", writer)
        recovery = (SOURCE / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        self.assertIn("Candidate->NativePhaseStartSequence!=NextPhase || Candidate->GetLog().GetNextSequence()!=NextPhase", recovery)

    def test_unique_actual_boss_and_legacy_receipt_boundary(self):
        writer = (SOURCE / "Runtime/OGGameCoreWorldCombat.cpp").read_text()
        self.assertIn("Authored transition boss is ambiguous in this encounter.", writer)
        recovery = (SOURCE / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        proof = recovery.split('if (Payload->HasField(TEXT("phase_transition")))', 1)[1]
        self.assertIn("Other.UnitEntityId!=BossId && Other.IdentityId==Edge->BossIdentityId &&", proof)
        self.assertIn("Other.SkillSet.CurrentForm==Edge->BossVersionId", proof)


if __name__ == "__main__":
    unittest.main()
