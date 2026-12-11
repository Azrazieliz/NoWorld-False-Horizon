"""Portable call-path check for outstanding World milliseconds at dispatch."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class WorldClockPendingDispatch(unittest.TestCase):
    def test_new_start_cannot_overtake_already_owed_world_clock(self):
        source = (SOURCE / "Runtime/OGGameCoreWorldCombat.cpp").read_text()
        start = source.split("bool UOGGameCoreSubsystem::BeginOwnedWorldAbility(", 1)[1]
        debt = start.index("WorldCombatFractionalMilliseconds>=1.0")
        self.assertLess(start.index("AdvanceOwnedWorldCombatTime(Error)"), debt)
        self.assertLess(debt, start.index("NativeWorldCastRequests.Add"))

    def test_runner_keeps_live_cast_but_does_not_dispatch_new_contact_while_behind(self):
        source = (SOURCE / "Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        tick = source.split("void UOGWorldAbilityExecutionComponent::TickComponent", 1)[1]
        debt = tick.index("if (Core->WorldCombatFractionalMilliseconds>=1.0) return;")
        self.assertLess(tick.index("EndLocalCast"), debt)
        self.assertLess(debt, tick.index("CommitContacts"))
        self.assertLess(debt, tick.index("SpawnActor<AOGNativeWorldProjectile>"))


if __name__ == "__main__":
    unittest.main()
