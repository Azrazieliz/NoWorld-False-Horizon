"""Portable contract for source-authored canonical World cancellation windows."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class WorldCanonicalCancelClock(unittest.TestCase):
    def test_native_begin_and_recovery_use_same_exact_accepted_cast_clock(self):
        runner = (SOURCE / "Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        self.assertIn("CurrentActions->BeginCanonicalAuthoredAction(State,*Core.Get(),BattleId,ActiveCast)", runner)
        self.assertIn("Actions->BeginCanonicalAuthoredAction(State,*Core.Get(),BattleId,ActiveCast)", runner)
        cpp = (SOURCE / "Private/Combat/OGWorldActionRuntime.cpp").read_text()
        body = cpp.split("::CanCancelTo(", 1)[1].split("::CanContinueInTraversalMode(", 1)[0]
        self.assertIn("if (CanonicalCastId.IsValid())", body)
        self.assertIn("Core->IsNativeEncounterAwaitingWorldRebind()", body)
        self.assertIn("Battle->ReadWorldCast(CanonicalCastId,Cast)", body)
        self.assertIn("Now-Cast.StartedAtMilliseconds", body)
        self.assertIn("Window.Allows(Elapsed, Destination)", body)


if __name__ == "__main__":
    unittest.main()
