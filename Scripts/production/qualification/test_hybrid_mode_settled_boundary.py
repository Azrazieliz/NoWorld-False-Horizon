"""Portable hybrid transition boundary checks, no native execution."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"

class HybridModeSettledBoundaryTests(unittest.TestCase):
    def test_world_pending_due_effect_cannot_be_erased_during_transition(self):
        codec = (SRC / "Combat/OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("E.NextWorldTickMilliseconds>=Now", codec)
        combat = (SRC / "Combat/OGWorldAbilityRuntime.cpp").read_text()
        setter = combat.split("FOGTurnBattle::SetExecutionModeMutating", 1)[1]
        effect = setter.index("NextWorldEffect>=0 && NextWorldEffect<=State.WorldElapsedMilliseconds")
        self.assertLess(effect, setter.index("State.ExecutionMode=Mode"))
        self.assertLess(effect, setter.index("I.NextWorldTickMilliseconds=Interval"))

    def test_gamecore_mode_change_observes_native_clock_and_staged_turn_contact(self):
        core = (SRC / "Runtime/OGGameCoreWorldCombat.cpp").read_text()
        setter = core.split("UOGGameCoreSubsystem::SetOwnedCombatExecutionMode", 1)[1].split(
            "UOGGameCoreSubsystem::BeginOwnedWorldAbility", 1)[0]
        self.assertLess(setter.index("AdvanceOwnedWorldCombatTime(Error)"),
                        setter.index("CanSetOwnedCombatExecutionMode(PhaseEdgeId,Error)"))
        self.assertIn("GetState().BattleId!=Encounter", setter)
        admission = core.split("UOGGameCoreSubsystem::CanSetOwnedCombatExecutionMode", 1)[1]
        self.assertIn("WorldCombatFractionalMilliseconds>=1.0", admission)
        self.assertIn("HasStagedTurnMotion(OwnedLuminousTurnBattle->GetState())", admission)

if __name__ == "__main__":
    unittest.main()
