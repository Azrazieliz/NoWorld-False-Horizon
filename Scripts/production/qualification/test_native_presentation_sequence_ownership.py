"""Portable ordering checks for native sequence ownership (not Unreal execution)."""
from pathlib import Path
import unittest

RUNTIME = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class NativePresentationSequenceOwnership(unittest.TestCase):
    def test_controller_reconciles_exact_binding(self):
        src=(RUNTIME/"OGNativePresentationSequence.cpp").read_text()
        find=src.split("::FindMotion(",1)[1].split("::ResolveLocalViewer(",1)[0]
        self.assertIn("DiscoverNativeBinding(",find)
        self.assertNotIn("Motion.IsValid() && Motion->GetOwner()==GetOwner()",find)
        self.assertLess(find.index("DiscoverNativeBinding("),find.index("Motion=Actual"))
        self.assertIn("Actual->IsRegistered()",find)

    def test_cue_registration_and_play_are_fenced_before_adoption(self):
        src=(RUNTIME/"OGNativePresentationSequence.cpp").read_text()
        cue=src.split("::PlayCue(",1)[1].split("::AdvanceSequence(",1)[0]
        self.assertIn("const auto RetainedSource=Source",cue)
        self.assertIn("const auto Runtime=Audio",cue)
        self.assertIn("Remaining->UnregisterEventDefinition(Event)",cue)
        self.assertLess(cue.index("Runtime->PlaySemanticEvent("),cue.index("OwnedAudio.Add("))
        self.assertLess(cue.index("OwnedAudio.Add("),cue.index("bPublished=true"))
        advance=src.split("::AdvanceSequence(",1)[1].split("::HandleMotionFinished(",1)[0]
        self.assertIn("if (!IsSequenceCurrent(Epoch)) return;",advance)
        self.assertIn("const auto Rule=Definition->Rules[ActiveRule]",advance)

    def test_retirement_detaches_before_callbacks(self):
        src=(RUNTIME/"OGNativePresentationSequence.cpp").read_text()
        for name,next_name in (("RetireAudio","CollectFinishedAudio"),("CollectFinishedAudio","EndSequence")):
            part=src.split("::"+name+"(",1)[1].split("::"+next_name+"(",1)[0]
            self.assertIn("const auto Snapshot=OwnedAudio",part)
            self.assertLess(part.index("OwnedAudio.RemoveAll("),part.index("UnregisterEventDefinition("))


if __name__ == "__main__":
    unittest.main()
