"""Portable runner custody across native World clock and contact callbacks."""
from pathlib import Path
import unittest


class WorldStepRunnerContinuity(unittest.TestCase):
    def test_committed_impact_does_not_complete_a_replaced_local_cast_step(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        commit = cpp.split("bool UOGWorldAbilityExecutionComponent::CommitContacts", 1)[1]
        commit = commit.split("bool UOGWorldAbilityExecutionComponent::CommitProjectileContact", 1)[0]
        self.assertIn("ApplyOwnedWorldAbilityStep(*this,ExpectedCast,Step,Contacts,Error)", commit)
        self.assertIn("if (ActiveCast==ExpectedCast && BattleId==ExpectedBattle) Completed.Add(Step);", commit)

    def test_old_tick_abandons_geometry_after_ownership_changes(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        tick = cpp.split("void UOGWorldAbilityExecutionComponent::TickComponent", 1)[1]
        tick = tick.split("void UOGWorldAbilityExecutionComponent::CancelActiveCast", 1)[0]
        self.assertIn("const auto TickCast=ActiveCast,TickBattle=BattleId;", tick)
        self.assertIn("if (!OwnsTick()) return;", tick)
        self.assertIn("Index<Specification.Steps.Num() && OwnsTick()", tick)
        self.assertIn("const auto Step=Specification.Steps[Index]", tick)
        self.assertIn("InitializeAcceptedStep(this,TickCast,Index,Step,Direction,Error)", tick)
        self.assertIn("if (!OwnsTick()) { if (IsValid(Projectile)) Projectile->Destroy(); return; }", tick)


if __name__ == "__main__":
    unittest.main()
