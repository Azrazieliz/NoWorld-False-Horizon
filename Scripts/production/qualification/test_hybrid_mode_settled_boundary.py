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
        self.assertLess(effect, setter.index("ConvertNativeCooldownClocks(Mode,Error)"))
        self.assertLess(effect, setter.index("ConvertNativeEffectClocks(Mode,Error)"))
        self.assertLess(setter.index("ConvertNativeEffectClocks(Mode,Error)"),
                        setter.index("State.ExecutionMode=Mode"))
        clocks = (SRC / "Combat/OGNativeEffectClocks.cpp").read_text()
        conversion = clocks.split("FOGTurnBattle::ConvertNativeEffectClocks", 1)[1].split(
            "FOGTurnBattle::AdvanceNativeEffectTurnClock", 1)[0]
        legacy = conversion.index("I.NextWorldTickMilliseconds=Interval")
        frozen_due = conversion.index("I.NextWorldTickMilliseconds<=State.WorldElapsedMilliseconds")
        self.assertLess(frozen_due, legacy)
        self.assertIn("return false;", conversion[frozen_due:legacy])
        exact_due = conversion.index("I.ExactClockRemainingUnits==0 || I.ExactClockNextPulseUnits==0")
        projection = conversion.index("ProjectNativeEffectClock(I,*D,Destination")
        self.assertLess(exact_due, projection)
        self.assertIn("return false;", conversion[exact_due:projection])
        # Failure must not publish the partially converted candidate.
        root = combat.split("bool FOGTurnBattle::SetExecutionMode(", 1)[1].split(
            "bool FOGTurnBattle::BindWorldTransitionTurnSlots(", 1)[0]
        self.assertIn("if (!Candidate.SetExecutionModeMutating(Mode,Error)) return false;", root)
        self.assertLess(root.index("Candidate.SetExecutionModeMutating"), root.index("CommitCombatCandidate"))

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
