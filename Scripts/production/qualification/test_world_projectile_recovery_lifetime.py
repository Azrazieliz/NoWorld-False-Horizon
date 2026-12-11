"""Portable contract for physical World projectile recovery under its original deadline."""
from pathlib import Path
import unittest


class WorldProjectileRecoveryLifetime(unittest.TestCase):
    def test_writer_captures_remaining_timer_and_recovery_cannot_extend_it(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        self.assertIn("bRecoveryPaused?RecoveryRemainingLife:GetLifeSpan()", cpp)
        recovery = cpp.split("bool UOGWorldAbilityExecutionComponent::RecoverAcceptedCast(", 1)[1]
        deadline = recovery.index("ElapsedMilliseconds>Step.ClosesAtMilliseconds")
        spawn = recovery.index("SpawnActor<AOGNativeWorldProjectile>")
        self.assertLess(deadline, spawn)
        self.assertIn("FMath::Min(State.RemainingLifeSeconds,RemainingContactSeconds)", recovery)
        self.assertIn("Projectile->RestoreCheckpoint(BoundedState,Error)", recovery)

    def test_legacy_saved_life_cannot_extend_accepted_window(self):
        remaining_seconds = lambda saved, close, elapsed: (
            None if elapsed > close else min(saved, max(.001, (close - elapsed) / 1000)))
        self.assertEqual(remaining_seconds(5., 5000, 4800), .2)
        self.assertEqual(remaining_seconds(.1, 5000, 4800), .1)
        self.assertEqual(remaining_seconds(5., 5000, 5000), .001)
        self.assertIsNone(remaining_seconds(5., 5000, 5001))


if __name__ == "__main__":
    unittest.main()
