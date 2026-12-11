"""Portable call-path evidence for live native appearance ownership."""
from pathlib import Path
import unittest

CPP=Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Characters/OGCharacterAppearanceComponent.cpp"


class NativeCharacterAppearanceResidency(unittest.TestCase):
    def test_hidden_candidate_rechecks_its_lease_before_replacing_visible_body(self):
        src=CPP.read_text()
        body=src.split("::InstallAppearance(",1)[1].split("::HasCompleteNativeAppearance(",1)[0]
        self.assertLess(body.index("CandidateController->BindNativeRigAndParts("),
                        body.index("CandidateLease->ValidateResidency(Error)"))
        self.assertLess(body.index("CandidateLease->ValidateResidency(Error)"),
                        body.index("ActiveDefinitionLease=MoveTemp(CandidateLease)"))

    def test_owned_or_preview_body_cannot_stay_authoritative_after_actual_mount_loss(self):
        src=CPP.read_text()
        complete=src.split("::HasCompleteNativeAppearance(",1)[1].split("::ValidateCurrentBinding(",1)[0]
        self.assertIn("ActiveDefinitionLease->ValidateResidency(ResidencyError)",complete)
        tick=src.split("::TickComponent(",1)[1].split("::ReleaseOwnedManifestation(",1)[0]
        self.assertIn("(bOwnedBound || bPreviewInitialized)",tick)
        self.assertLess(tick.index("ActiveDefinitionLease->ValidateResidency(Error)"),tick.index("ReleaseAppearance(false)"))
        self.assertLess(tick.index("ReleaseAppearance(false)"),tick.index("ApplyExpressionWeights()"))
        self.assertIn("SetComponentTickEnabled(bOwnedBound || bPreviewInitialized",src)


if __name__=="__main__":
    unittest.main()
