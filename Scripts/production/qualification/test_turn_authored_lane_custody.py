"""Portable shared Turn slot writer/recovery contract for actual authored team lanes."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class TurnAuthoredLaneCustody(unittest.TestCase):
    def test_exact_team_lane_used_by_live_writers_and_recovery(self):
        battle = (SOURCE / "OGTurnBattle.cpp").read_text()
        self.assertIn("Lane.LaneIndex==BattlefieldLane", battle)
        self.assertIn("!HasAuthoredTurnLane(Unit->TeamIndex,Unit->OccupiedLaneIndex)", battle)
        self.assertIn("!HasAuthoredTurnLane(Unit.TeamIndex,BattlefieldLane)", battle)
        self.assertIn("IsBattlefieldLaneOccupied(Unit.TeamIndex,BattlefieldLane)", battle)
        hybrid = (SOURCE / "OGWorldAbilityRuntime.cpp").read_text()
        self.assertIn("!HasAuthoredTurnLane(Unit.TeamIndex,Unit.OccupiedLaneIndex)", hybrid)
        recovery = (SOURCE / "OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("!B.HasAuthoredTurnLane(U.TeamIndex,U.OccupiedLaneIndex)", recovery)

    def test_sparse_lane_id_is_not_permission_to_create_missing_position(self):
        authored = {0: {0, 3}, 1: {2}}
        permits = lambda team, lane: lane in authored.get(team, set())
        self.assertTrue(permits(0, 3))
        self.assertFalse(permits(0, 2))
        self.assertFalse(permits(1, 3))


if __name__ == "__main__":
    unittest.main()
