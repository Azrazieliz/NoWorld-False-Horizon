"""Portable physical recipient custody checks for World action ingress."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"

class WorldImpactTargetCustodyTests(unittest.TestCase):
    def test_world_deliveries_retain_exact_hit_actor_until_core_admission(self):
        cpp = (SRC / "Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        query = cpp.split("UOGWorldAbilityExecutionComponent::QueryContacts", 1)[1].split(
            "UOGWorldAbilityExecutionComponent::CommitContacts", 1)[0]
        self.assertIn("TArray<FOGWorldPhysicalContact>& Out", query)
        self.assertIn("AddPhysicalContact(Out,Unit.UnitEntityId,Actor)", query)
        self.assertEqual(query.count("AddPhysicalContact(Out,Id,Actor)"), 2)
        projectile = cpp.split("UOGWorldAbilityExecutionComponent::CommitProjectileContact", 1)[1]
        self.assertIn("AddPhysicalContact(PhysicalContacts,Id,Contact)", projectile)
        self.assertIn("CommitContacts(Step,PhysicalContacts,Error)", projectile)

    def test_clock_callbacks_cannot_move_a_hit_to_the_replacement_body(self):
        cpp = (SRC / "Private/Runtime/OGGameCoreWorldCombat.cpp").read_text()
        impact = cpp.split("UOGGameCoreSubsystem::ApplyOwnedWorldAbilityStep(", 1)[1].split(
            "UOGGameCoreSubsystem::CancelOwnedWorldAbility", 1)[0]
        clock = impact.index("AdvanceOwnedWorldCombatTime")
        actor = impact.index("Contact.Body.Get()")
        match = impact.index("Battle,Contact.UnitId)==Actual")
        eligible = impact.index("FilterWorldContacts")
        self.assertLess(clock, actor)
        self.assertLess(actor, match)
        self.assertLess(match, eligible)
        self.assertIn("ImpactBodies.FindRef(Id).Get()", impact)

if __name__ == "__main__":
    unittest.main()
