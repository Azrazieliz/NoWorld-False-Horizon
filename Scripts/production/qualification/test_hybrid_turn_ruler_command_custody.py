"""Portable source contract for Turn-only commands in a World-opening hybrid."""
from pathlib import Path
import unittest


SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class HybridTurnRulerCommandCustody(unittest.TestCase):
    def test_existing_encounter_retains_slots_only_for_authored_turn(self):
        plan = (SOURCE / "Combat/OGNativeEncounterDefinition.cpp").read_text()
        self.assertIn("return OpeningMode==EOGCombatExecutionMode::Turn ||", plan)
        self.assertIn("Edge.From==OpeningMode && Edge.To==EOGCombatExecutionMode::Turn", plan)
        self.assertIn("!HasAuthoredTurnPhase(Mode,CombatPhaseEdges) && !RulerCommands.IsEmpty()", plan)
        self.assertIn("const bool bRetainTurnFormation=HasAuthoredTurnPhase(Mode,CombatPhaseEdges)", plan)
        self.assertIn("Candidate.RulerCommandSlots[Slot] = RulerCommands[Slot].Id", plan)
        opening = (SOURCE / "Runtime/OGGameCoreNativeEncounters.cpp").read_text()
        self.assertIn("!Definition.RulerCommands.ContainsByPredicate", opening)

    def test_world_does_not_offer_or_execute_retained_command(self):
        projection = (SOURCE / "Runtime/OGGameCoreRulerTurnCommands.cpp").read_text()
        mode_gate = "State.ExecutionMode != EOGCombatExecutionMode::Turn"
        reader = projection.split("bool UOGGameCoreSubsystem::ReadRulerTurnCommandsFor", 1)[1]
        self.assertLess(reader.index(mode_gate), reader.index("FindCommand(Id)"))
        self.assertIn("if (!Offer || !Offer->bAvailable || !Command)", projection)
        execution = (SOURCE / "Combat/OGRulerTurnCommand.cpp").read_text()
        mutation = execution.split("bool FOGTurnBattle::ApplyRulerCommand", 1)[1]
        self.assertLess(mutation.index(mode_gate), mutation.index("Definition.TryReadClockAdmission"))


if __name__ == "__main__":
    unittest.main()
