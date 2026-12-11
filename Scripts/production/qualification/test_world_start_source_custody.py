"""Portable World start admission and synchronous callback-boundary checks."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"

class WorldStartSourceCustodyTests(unittest.TestCase):
    def test_start_rechecks_exact_runner_after_clock_callbacks(self):
        cpp = (SRC / "Private/Runtime/OGGameCoreWorldCombat.cpp").read_text()
        start = cpp.split("UOGGameCoreSubsystem::BeginOwnedWorldAbility(", 1)[1].split(
            "UOGGameCoreSubsystem::ApplyOwnedWorldAbilityStep(", 1)[0]
        self.assertIn("const UOGWorldAbilityExecutionComponent& Runner", start)
        advance = start.index("AdvanceOwnedWorldCombatTime")
        match = start.index("SourceBody!=Runner.GetOwner()")
        proof = start.index("Runner.OwnsPendingStart")
        write = start.index('ExecuteWorldCombatMutation(TEXT("combat.world_cast_started")')
        self.assertLess(advance, match)
        self.assertLess(match, proof)
        self.assertLess(proof, write)

    def test_runner_does_not_read_old_battle_after_canonical_start(self):
        cpp = (SRC / "Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        begin = cpp.split("UOGWorldAbilityExecutionComponent::BeginNativeAction(", 1)[1].split(
            "UOGWorldAbilityExecutionComponent::OwnsAcceptedImpact(", 1)[0]
        start = begin.index("BeginOwnedWorldAbility(*this,Pending")
        self.assertLess(begin.index("PendingProof(PendingStart,&Witness)"), start)
        suffix = begin[start:].split("UOGWorldAbilityExecutionComponent::OwnsPendingStart", 1)[0]
        self.assertIn("AcceptedBattle->ReadWorldCastRecovery", suffix)
        self.assertNotIn("=Battle->GetState()", suffix)
        self.assertIn("PendingStart->Action!=&Action", begin)
        self.assertIn("PendingStart->Battle!=Battle.GetState().BattleId", begin)
        self.assertIn("PendingStart->Controller.Get()", begin)

if __name__ == "__main__":
    unittest.main()
