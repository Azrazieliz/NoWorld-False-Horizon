"""Portable regression for representable authored Turn scheduling at the endpoint."""
from pathlib import Path
import unittest


class AuthoredTimelineEndpoint(unittest.TestCase):
    def test_only_actual_next_clock_is_required_to_fit(self):
        cpp = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGTurnBattle.cpp").read_text()
        schedule = cpp.split("int64 AuthoredDelay=0;", 1)[1].split("// Action ownership", 1)[0]
        self.assertIn("!OGCheckedCombatClock::TryAdd(State.CurrentActionValue,AuthoredDelay,AuthoredNext))", schedule)
        self.assertIn("StandardNext=OGCheckedCombatClock::TryAdd(State.CurrentActionValue,StandardDelay,BaselineNext)", schedule)
        self.assertIn("?BaselineNext:Source->NextActionValue;", schedule)
        self.assertLess(schedule.index("?BaselineNext:Source->NextActionValue;"), schedule.index("Source->NextActionValue=AuthoredNext;"))

    def test_wide_speed_can_put_a_real_deadline_at_exact_endpoint(self):
        maximum = (1 << 63) - 1
        now, delay = maximum - 2, 4
        authored = delay * 100 // 200
        self.assertEqual(now + authored, maximum)
        self.assertGreater(now + delay, maximum)


if __name__ == "__main__":
    unittest.main()
