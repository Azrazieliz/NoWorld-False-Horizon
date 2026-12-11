"""Portable World cadence proof: actual native finish, not a notification name."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"

class WorldSourceNaturalFinishTests(unittest.TestCase):
    def test_world_callback_requires_exact_tracked_playback_and_natural_witness(self):
        component = (SRC / "Private/Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        handler = component.split("UOGWorldAbilityExecutionComponent::HandleSourceMotionFinished(", 1)[1].split(
            "UOGWorldAbilityExecutionComponent::IsRecoveryPaused", 1)[0]
        self.assertIn("Source==SourceMotion.Get()", handler)
        self.assertIn("Action==SourceMotionAction && MotionId==SourceMotionId", handler)
        self.assertIn("IsDispatchingNaturalCombatPlaybackEnd(ActiveCast,MotionId,TOptional<uint64>(SourcePlaybackGeneration))", handler)
        self.assertNotIn("GetFinishingCombatReceipt", handler)
        self.assertIn("Motion.OnNativeMotionFinished.AddUObject", component)
        self.assertIn("SourceMotion->OnNativeMotionFinished.RemoveAll(this)", component)
        self.assertIn("SourceMotion->CurrentMotionId==SourceMotionId", component)
        self.assertIn("SourceMotion->GetPlaybackGeneration()==SourcePlaybackGeneration", component)

    def test_natural_playback_and_turn_opt_in_remain_distinct(self):
        header = (SRC / "Public/Animation/OGSharedMotionControllerComponent.h").read_text()
        self.assertIn("bDispatchingAuthoredNaturalContact && IsDispatchingNaturalCombatPlaybackEnd", header)
        motion = (SRC / "Private/Animation/OGSharedMotionControllerComponent.cpp").read_text()
        tick = motion.split("if (!bLooping && SourceTime >= SequenceSeconds)", 1)[1]
        self.assertLess(tick.index("NaturalWitness(NaturalCombatCompletionGeneration"),
                        tick.index("OnNativeMotionFinished.Broadcast"))
        explicit = motion.split("UOGSharedMotionControllerComponent::CompleteCombatAction", 1)[1]
        self.assertIn("OnNativeMotionFinished.Broadcast", explicit)
        self.assertNotIn("NaturalWitness", explicit)

if __name__ == "__main__":
    unittest.main()
