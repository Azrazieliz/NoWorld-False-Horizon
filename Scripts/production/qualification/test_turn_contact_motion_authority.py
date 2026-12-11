"""Portable exact Turn motion and authored contact custody checks."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"

class TurnContactMotionAuthorityTests(unittest.TestCase):
    def test_exact_skill_branch_owns_stage_and_settlement_motion(self):
        source = (SRC / "Private/Combat/OGTurnContactActionComponent.cpp").read_text()
        stage = source.split("UOGTurnContactActionComponent::StageActualTurnAction", 1)[1].split(
            "UOGTurnContactActionComponent::HandleSourceContact", 1)[0]
        self.assertLess(stage.index("ExpectedMotion!=ApprovedMotionSemantic"),
                        stage.index("StartImmediateCombatAction"))
        commit = source.split("UOGTurnContactActionComponent::ResolveSourceMotionEvent", 1)[1].split(
            "UOGTurnContactActionComponent::HandleSourceMotionFinished", 1)[0]
        self.assertLess(commit.index("ExactTurnMotion(*Battle,*Source,Expanded)!=SourceSemantic"),
                        commit.index("ApplyOwnedTurnActionTransaction"))

    def test_source_marker_must_have_a_live_generation_witness(self):
        motion = (SRC / "Private/Animation/OGSharedMotionControllerComponent.cpp").read_text()
        self.assertLess(motion.index("MarkerWitness(AuthoredContactGeneration"),
                        motion.index("OnAuthoredContact.Broadcast"))
        witness = (SRC / "Public/Animation/OGSharedMotionControllerComponent.h").read_text()
        self.assertIn("AuthoredContactGeneration.GetValue()==PlaybackGeneration", witness)
        self.assertIn("Receipt==ActiveCombatReceipt", witness)
        source = (SRC / "Private/Combat/OGTurnContactActionComponent.cpp").read_text()
        marker = source.split("UOGTurnContactActionComponent::HandleSourceContact(", 1)[1].split(
            "UOGTurnContactActionComponent::ResolveSourceMotionEvent(", 1)[0]
        self.assertLess(marker.index("IsDispatchingCombatAuthoredContact"),
                        marker.index("ResolveSourceMotionEvent"))
        self.assertIn("ResolveSourceMotionEvent(SourceSemantic,StagedMotionId,false)", source)
        self.assertIn("ResolveSourceMotionEvent(GameplayAction,MotionId,true)", source)

    def test_explicit_completion_cannot_set_natural_completion_witness(self):
        motion = (SRC / "Private/Animation/OGSharedMotionControllerComponent.cpp").read_text()
        self.assertIn("bAuthoredNaturalContact=bNaturalCompletionContact", motion)
        self.assertLess(motion.index("NaturalWitness(NaturalCombatCompletionGeneration"),
                        motion.index("OnNativeMotionFinished.Broadcast"))
        explicit = motion.split("UOGSharedMotionControllerComponent::CompleteCombatAction", 1)[1]
        self.assertIn("OnNativeMotionFinished.Broadcast", explicit)
        self.assertNotIn("NaturalWitness", explicit)
        contact = (SRC / "Private/Combat/OGTurnContactActionComponent.cpp").read_text()
        self.assertIn("!Motion->IsDispatchingNaturalCombatCompletion(StagedAction.ActionId,StagedMotionId)", contact)

if __name__ == "__main__":
    unittest.main()
