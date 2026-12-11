"""Portable source contract for Turn reserve succession scheduling."""
from pathlib import Path
import unittest


class ReserveEntrySpeed(unittest.TestCase):
    def test_promotion_uses_exact_ordinary_speed_before_state_mutation(self):
        source = (Path(__file__).resolve().parents[3] /
                  "Source/OfflineGame/Private/Combat/OGTurnBattle.cpp").read_text()
        body = source.split("bool FOGTurnBattle::PromoteIntoLane(", 1)[1]
        resolve = body.index("NativeEffectActionDelay(Unit,FMath::Max<int64>(1,Unit.DefaultActionDelay),EntryDelay,Error)")
        schedule = body.index("TryAdd(State.CurrentActionValue,EntryDelay,EntryValue)")
        activate = body.index("Unit.Presence=EOGCombatPresence::Active")
        self.assertLess(resolve, schedule)
        self.assertLess(schedule, activate)
        self.assertIn("Unit.NextActionValue=FMath::Max(Unit.NextActionValue,EntryValue)", body)
        self.assertIn("OGCombatEventNames::Entry()", body)


if __name__ == "__main__":
    unittest.main()
