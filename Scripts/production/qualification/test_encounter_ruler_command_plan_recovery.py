"""Portable source contract for restoring only Ruler Commands the plan granted."""
from pathlib import Path
import unittest


SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class EncounterRulerCommandPlanRecovery(unittest.TestCase):
    def test_pinned_command_matches_original_plan_not_merely_installed_id(self):
        custody = (SOURCE / "Runtime/OGGameCoreEncounterDefinitions.cpp").read_text()
        pin = custody.split("bool UOGGameCoreSubsystem::PinEncounterDefinitions", 1)[1]
        plan_scope = pin.index("State.EncounterDefinitionId.IsValid() && !Id.IsEmpty()")
        exact_source = pin.index("Plan->RulerCommands.ContainsByPredicate", plan_scope)
        exact_id = pin.index("Ref.Id==Id", exact_source)
        acquire = pin.index("PinDeclared(UOGRulerTurnCommand::SystemId(),Id)")
        self.assertLess(exact_id, acquire)
        self.assertNotIn("State.ExecutionMode", pin[plan_scope:acquire])
        opening = (SOURCE / "Runtime/OGGameCoreNativeEncounters.cpp").read_text()
        self.assertIn("!Definition.RulerCommands.ContainsByPredicate", opening)

    def test_recovery_checks_before_publishing(self):
        recovery = (SOURCE / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        self.assertLess(
            recovery.index("if (!PinEncounterDefinitions(*Candidate,RecoveredConsumers,Error))"),
            recovery.index("ActiveEncounterDefinitionConsumers=MoveTemp(RecoveredConsumers)"),
        )
        checkpoint = (SOURCE / "Combat/OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("!Commands.Contains(Usage.Key)", checkpoint)
        self.assertIn("!Commands.Contains(Cooldown.Key)", checkpoint)


if __name__ == "__main__":
    unittest.main()
