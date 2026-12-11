"""Portable contract: a committed projectile step does not persist live geometry."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class WorldSettledProjectileCheckpoint(unittest.TestCase):
    def test_candidate_step_not_stale_runner_snapshot_controls_persistence(self):
        cpp = (SOURCE / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        persist = cpp.split("bool UOGGameCoreSubsystem::PersistNativeEncounter", 1)[1]
        capture = persist.index("Runner->CapturePresentationCheckpoint(Saved)")
        authoritative = persist.index("Candidate.ReadWorldCastRecovery(Saved.CastId,Root,Spec,Settled,Started)")
        prune = persist.index("return Settled.Contains(Projectile.StepIndex);", authoritative)
        self.assertLess(capture, authoritative)
        self.assertLess(prune, persist.index("VerifyPhysicalRecoveryCheckpoint"))
        self.assertNotIn("Saved.SpawnedSteps.Remove", persist[:prune])

    def test_live_runner_can_still_hold_projectile_until_transaction_returns(self):
        cpp = (SOURCE / "Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        hit = cpp.split("void AOGNativeWorldProjectile::OnPhysicalHit", 1)[1]
        hit = hit.split("void AOGNativeWorldProjectile::Tick", 1)[0]
        self.assertLess(hit.index("Source->CommitProjectileContact"), hit.rindex("Destroy();"))
        self.assertIn("if (Completed.Contains(State.StepIndex)) continue;", cpp)


if __name__ == "__main__":
    unittest.main()
