"""Portable contract: only this runner's issued native projectile can report its hit."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class WorldProjectileContactLease(unittest.TestCase):
    def test_projectile_submission_is_private_and_exactly_borrowed(self):
        header = (SOURCE / "Public/Combat/OGWorldAbilityExecutionComponent.h").read_text()
        projectile, runner = header.split("class OFFLINEGAME_API UOGWorldAbilityExecutionComponent", 1)
        self.assertIn("InitializeAcceptedStep", projectile.split("private:", 1)[1])
        self.assertNotIn("CommitProjectileContact", runner.split("private:", 1)[0])
        self.assertIn("friend class AOGNativeWorldProjectile;", runner)
        cpp = (SOURCE / "Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        self.assertIn("CommitProjectileContact(this,CastId,StepIndex,Other,ContactPoint,Error)", cpp)
        gate = cpp.split("::CommitProjectileContact(", 1)[1].split("::TickComponent", 1)[0]
        self.assertIn("Projectile->Source.Get()!=this", gate)
        self.assertIn("Projectile->CastId!=Cast", gate)
        self.assertIn("Projectile->StepIndex!=Step", gate)
        self.assertIn("!SpawnedProjectiles.Contains(Step)", gate)
        self.assertLess(gate.index("P.Get()==Projectile"), gate.index("AddPhysicalContact"))


if __name__ == "__main__":
    unittest.main()
