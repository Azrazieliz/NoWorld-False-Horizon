"""Portable World-origin Turn formation handoff checks."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"

class WorldOriginTurnSlotBindingTests(unittest.TestCase):
    def test_existing_world_origin_and_turn_checkpoint_have_distinct_lane_requirements(self):
        battle = (SRC / "OGTurnBattle.cpp").read_text()
        self.assertIn("for (auto& Unit:State.Units) Unit.OccupiedLaneIndex=INDEX_NONE", battle)
        checkpoint = (SRC / "OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("S.ExecutionMode==EOGCombatExecutionMode::Turn && U.CanAct()", checkpoint)
        self.assertIn("U.OccupiedLaneIndex<0", checkpoint)
        world = (SRC / "OGWorldAbilityRuntime.cpp").read_text()
        switch = world.split("FOGTurnBattle::SetExecutionModeMutating", 1)[1]
        self.assertIn("!BindWorldTransitionTurnSlots(Error) || !ValidateInitialState(Error,true)", switch)

    def test_handoff_binds_only_active_missing_slots_using_authored_lanes(self):
        world = (SRC / "OGWorldAbilityRuntime.cpp").read_text()
        bind = world.split("FOGTurnBattle::BindWorldTransitionTurnSlots(", 1)[1].split(
            "FOGTurnBattle::SetExecutionModeMutating", 1)[0]
        self.assertIn("Unit.CanAct() && Unit.OccupiedLaneIndex!=INDEX_NONE", bind)
        self.assertIn("!Unit.CanAct() || Unit.OccupiedLaneIndex!=INDEX_NONE", bind)
        self.assertIn("Lane.OrderedUnitIds.Contains(Unit.UnitEntityId)", bind)
        self.assertIn("Slots.Contains(Origin->LaneIndex)", bind)
        self.assertIn("OccupiedLaneIndex=Assignment.Value", bind)
        existing, promotion = bind.split("OccupiedLaneIndex=Assignment.Value", 1)
        self.assertNotIn("PromoteIntoLane", existing)
        self.assertIn("HasAuthoredTurnLane(Unit.TeamIndex,Unit.OccupiedLaneIndex)", existing)
        self.assertIn("if (IsBattlefieldLaneOccupied(Team.TeamIndex,Index)) continue;", promotion)
        self.assertIn("!Reserve->IsAlive() || Reserve->Presence!=EOGCombatPresence::Reserve", promotion)
        self.assertIn('PromoteIntoLane(*Reserve,Index,TEXT("world_phase_entry"),Error)', promotion)
        self.assertNotIn("NextActionValue=", bind)

if __name__ == "__main__":
    unittest.main()
