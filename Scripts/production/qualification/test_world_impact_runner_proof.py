"""Portable check of the actual native impact producer/consumer wiring."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class WorldImpactRunnerProofTests(unittest.TestCase):
    def test_only_accepted_physical_runner_reaches_world_impact_commit(self):
        header = (SOURCE / "Public/Runtime/OGGameCoreSubsystem.h").read_text()
        self.assertIn("friend class UOGWorldAbilityExecutionComponent;", header)
        self.assertIn("ApplyOwnedWorldAbilityStep(const UOGWorldAbilityExecutionComponent& Runner", header)
        native = (SOURCE / "Private/Runtime/OGGameCoreWorldCombat.cpp").read_text()
        impact = native.split("UOGGameCoreSubsystem::ApplyOwnedWorldAbilityStep(", 1)[1]
        impact = impact.split("bool UOGGameCoreSubsystem::", 1)[0]
        self.assertGreater(impact.index("Runner.OwnsAcceptedImpact"), impact.index("AdvanceOwnedWorldCombatTime"))
        self.assertLess(impact.index("Runner.OwnsAcceptedImpact"), impact.index("TGuardValue<bool>"))
        self.assertIn("Runner.GetOwner()!=SourceBody", impact)
        component = (SOURCE / "Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        self.assertIn("ApplyOwnedWorldAbilityStep(*this,ExpectedCast,Step,Contacts,Error)", component)
        proof = component.split("::OwnsAcceptedImpact(", 1)[1].split("::IsAcceptedBodyCurrent(", 1)[0]
        for check in ("BattleId==Battle", "ActiveCast==Accepted.ActionId", "Root.SourceUnitId==Accepted.SourceUnitId",
                      "Root.SkillId==Accepted.SkillId", "!Completed.Contains(Step)", "IsAcceptedBodyCurrent()"):
            self.assertIn(check, proof)


if __name__ == "__main__":
    unittest.main()
