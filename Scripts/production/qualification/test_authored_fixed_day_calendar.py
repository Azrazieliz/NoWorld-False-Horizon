"""Portable exact oracle and source contract for authored fixed-day calendars."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"
INT64_MAX = (1 << 63) - 1
INT64_MIN = -(1 << 63)


class AuthoredFixedDayCalendarTests(unittest.TestCase):
    def test_existing_consumers_share_calendar_identity_and_exact_evaluator(self):
        time = (ROOT / "World/OGWorldTimeService.cpp").read_text(encoding="utf-8")
        self.assertIn("::MakeFixedDayCalendarResolver(", time)
        body = time.split("::MakeFixedDayCalendarResolver(", 1)[1]
        self.assertIn("Query.CalendarId != CalendarId", body)
        self.assertIn("static_cast<uint64>(Query.EndLocalTick) - static_cast<uint64>(Query.StartLocalTick)", body)
        self.assertIn("Query.bStrictlyMoreThan ? Elapsed > Threshold : Elapsed >= Threshold", body)
        for file in ("Runtime/OGCanonicalClockRuntime.cpp", "Combat/OGDiagnosticGacha.cpp"):
            self.assertIn("FOGWorldTimeService::MakeFixedDayCalendarResolver(",
                          (ROOT / file).read_text(encoding="utf-8"))

    def test_exact_five_day_boundary_signed_epochs_and_unreachable_duration(self):
        def elapsed(start, end, per_day, days, strict):
            delta = end - start
            threshold = per_day * days
            return delta > threshold if strict else delta >= threshold
        self.assertFalse(elapsed(-10, 4, 3, 5, False))
        self.assertTrue(elapsed(-10, 5, 3, 5, False))
        self.assertFalse(elapsed(-10, 5, 3, 5, True))
        self.assertTrue(elapsed(-10, 6, 3, 5, True))
        self.assertTrue(elapsed(INT64_MIN, INT64_MAX, INT64_MAX, 2, True))
        self.assertFalse(elapsed(INT64_MIN, INT64_MAX, INT64_MAX, 3, False))


if __name__ == "__main__":
    unittest.main()
