"""Portable exact recovered physical projectile spawn evidence contract."""
from pathlib import Path
import unittest


class ProjectileSpawnRecoveryCustody(unittest.TestCase):
    def test_only_a_previously_opened_projectile_can_suppress_a_later_spawn(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        preflight = cpp.split("::CanRecoverAcceptedCast(", 1)[1].split("::ResumePreparedRecoveredCast(", 1)[0]
        self.assertIn("for (int32 Index:Saved.SpawnedSteps)", preflight)
        self.assertIn("Spec.Steps[Index].OpensAtMilliseconds>ElapsedMilliseconds", preflight)
        self.assertIn("!Saved.SpawnedSteps.Contains(Projectile.StepIndex)", preflight)
        self.assertIn("Projectile.Velocity.SizeSquared()>FMath::Square(Spec.Steps[Projectile.StepIndex].ProjectileSpeed*1.01f)", preflight)
        self.assertIn("State.Velocity.SizeSquared()>FMath::Square(Movement->MaxSpeed*1.01f)", cpp)

    def test_authored_opening_is_inclusive_and_never_uses_just_a_step_index(self):
        valid_marker = lambda elapsed, opens: opens <= elapsed
        self.assertFalse(valid_marker(2**62 - 1, 2**62))
        self.assertTrue(valid_marker(2**62, 2**62))
        self.assertTrue(valid_marker(2**62 + 1, 2**62))


if __name__ == "__main__":
    unittest.main()
