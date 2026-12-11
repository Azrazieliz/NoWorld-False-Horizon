"""Portable contract: a completed checkpoint must match real terminal battle state."""
from pathlib import Path
import unittest


class NativeTerminalCheckpointCustody(unittest.TestCase):
    def test_terminal_restore_matches_current_shared_contender_and_end_writer(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("S.KeepsTeamInContention(Unit)", cpp)
        self.assertIn("ContendingTeams.Num()>1", cpp)
        self.assertIn("!B.WorldCasts.IsEmpty()", cpp)
        self.assertIn("!Unit.NativeEffects.IsEmpty()", cpp)
        self.assertIn("E.Type==EOGCombatLogEventType::BattleEnded", cpp)
        self.assertIn("BattleEndReceipts!=(S.Status==EOGTurnBattleStatus::Completed?1:0)", cpp)

    def test_reference_terminal_requires_settled_contenders_without_guessing_running_state(self):
        admits = lambda completed, contenders, casts, effects, ended: (
            ended == (1 if completed else 0) and
            (not completed or (contenders <= 1 and not casts and not effects)))
        self.assertTrue(admits(True, 0, False, False, 1))
        self.assertTrue(admits(True, 1, False, False, 1))
        self.assertTrue(admits(False, 1, True, True, 0))
        self.assertFalse(admits(True, 2, False, False, 1))
        self.assertFalse(admits(True, 1, True, False, 1))
        self.assertFalse(admits(True, 1, False, True, 1))
        self.assertFalse(admits(True, 1, False, False, 0))


if __name__ == "__main__":
    unittest.main()
