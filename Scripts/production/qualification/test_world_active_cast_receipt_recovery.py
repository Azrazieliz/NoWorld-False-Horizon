"""Portable contract: a recovered World cast must still be held in its receipt."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class WorldActiveCastReceiptRecovery(unittest.TestCase):
    def test_exact_writer_and_recovery_projection(self):
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        recovery = (SOURCE / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        for field in ("active_world_casts", "cast_id", "source_unit_id", "skill_id",
                      "started_ms_exact", "ends_ms_exact", "completed_steps", "costs_paid"):
            self.assertIn(f'TEXT("{field}")', journal)
            self.assertIn(f'TEXT("{field}")', recovery)
        self.assertIn("Rows->Num()!=Active.Num()", recovery)
        self.assertIn("Seen.Contains(CastId)", recovery)
        self.assertIn("!Battle.ReadWorldCast(CastId,View)", recovery)

    def test_check_runs_before_world_bodies_rebind_and_retains_legal_legacy(self):
        recovery = (SOURCE / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        self.assertIn('if (!Payload->HasField(TEXT("active_world_casts"))) return true;', recovery)
        check = recovery.index("!VerifyCommittedWorldCastProjection(*Candidate,Committed,Error)")
        self.assertLess(check, recovery.index("!VerifyPhysicalRecoveryCheckpoint(*Candidate,Physical", check))
        self.assertLess(check, recovery.index("NativeWorldCastRequests=MoveTemp(RestoredRequests)", check))


if __name__ == "__main__":
    unittest.main()
