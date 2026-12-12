"""Portable shared player/AI projectile contact validation contract."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class WorldProjectileVisibility(unittest.TestCase):
    def test_exact_leased_impact_observes_authored_visibility_at_actual_contact(self):
        cpp = (SOURCE / "Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        hit = cpp.split("::OnPhysicalHit(", 1)[1].split("::Tick(", 1)[0]
        self.assertIn("ContactPoint.ContainsNaN() || LaunchOrigin.ContainsNaN()", hit)
        self.assertIn("CommitProjectileContact(this,CastId,StepIndex,Other,ContactPoint,Error)", hit)
        commit = cpp.split("::CommitProjectileContact(", 1)[1].split("::TickComponent(", 1)[0]
        self.assertLess(commit.index("P.Get()==Projectile"), commit.index("bRequireLineOfSight"))
        self.assertIn("Projectile->LaunchOrigin,ContactPoint,", commit)
        self.assertIn("AcceptedStep.VisibilityChannel,Projectile", commit)
        self.assertLess(commit.index("bRequireLineOfSight"), commit.index("CommitContacts(Step,PhysicalContacts,Error)"))
        self.assertIn("FOGNativeCombatSpatialQuery::LineOfSight(*World,*Source,*Target,From,To,Channel,false,Visible,Error,AlsoIgnore)", cpp)
        spatial = (SOURCE / "Private/Combat/OGNativeCombatSpatialQuery.cpp").read_text()
        self.assertIn("if (AdditionalIgnored) Query.AddIgnoredActor(AdditionalIgnored)", spatial)
        self.assertIn("World.LineTraceSingleByChannel(Hit,From,To,Channel,Query) || Hit.GetActor()==&Target", spatial)


if __name__ == "__main__":
    unittest.main()
