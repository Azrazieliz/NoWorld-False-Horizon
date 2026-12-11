"""Portable source contract for delayed prior activation and resumed due completion."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ResumedActivationFloorTests(unittest.TestCase):
    def test_clock_proves_activation_before_resolver_and_uses_actual_floor(self):
        src = (ROOT / "Runtime/OGCanonicalClockRuntime.cpp").read_text(encoding="utf-8").split(
            "::DrainDueActions(", 1)[1]
        self.assertIn("Director.ReadCanonicalActivation(Entry.Schedule, State.CurrentWorldTick, Activation, OutError)", src)
        self.assertLess(src.index("Director.ReadCanonicalActivation("), src.index("if (!Resolver(Store,"))
        self.assertIn("FMath::Max(NominalCompletionTick, Activation.WorldTick)", src)
        self.assertIn("Entry.Action.bDeferredUntilActive ? State.CurrentWorldTick : Entry.Schedule.ScheduledStartWorldTick", src)
        director = (ROOT / "World/OGWorldDirectorService.cpp").read_text(encoding="utf-8")
        self.assertIn("return CompleteScheduleWithAuthority(ScheduleId,WorldTick,OutcomeJson,false,OutError);", director)
        terminal = director.split("::CompleteScheduleWithAuthority(", 1)[1].split(
            "\nbool FOGWorldDirectorService::", 1)[0]
        self.assertIn("ReadCanonicalActivation(Schedule, WorldTick,", terminal)

    def test_valid_late_activation_does_not_backdate_completion(self):
        def completion(scheduled, activation, observed, deferred):
            return max(observed if deferred else scheduled, activation)
        self.assertEqual(completion(10, 10, 100, False), 10)
        self.assertEqual(completion(10, 70, 100, False), 70)
        self.assertEqual(completion(10, 70, 100, True), 100)


if __name__ == "__main__":
    unittest.main()
