"""Portable contract: a source-authored World-to-Turn phase retains its real formation."""
from pathlib import Path
import unittest


class NativeHybridAuthoredFormation(unittest.TestCase):
    def test_only_plans_with_turn_keep_lanes_without_activating_them_during_world(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGNativeEncounterDefinition.cpp").read_text()
        body = cpp.split("::Assemble(", 1)[1].split("::PrepareDefinition_Implementation(", 1)[0]
        self.assertIn("bRetainTurnFormation=HasAuthoredTurnPhase(Mode,CombatPhaseEdges)", body)
        predicate = cpp.split("bool HasAuthoredTurnPhase(", 1)[1].split("bool RankBandPairOverlaps(", 1)[0]
        self.assertIn("Edge.From==OpeningMode && Edge.To==EOGCombatExecutionMode::Turn", predicate)
        self.assertEqual(body.count("if (bRetainTurnFormation)"), 2)
        self.assertIn("if (Mode==EOGCombatExecutionMode::Turn)", body)
        self.assertIn("Unit.OccupiedLaneIndex=INDEX_NONE;", body)
        self.assertIn("Team.Lanes.Add(MoveTemp(Slot))", body)


if __name__ == "__main__":
    unittest.main()
