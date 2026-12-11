"""Portable check that real streamed ecology rewards require native contact."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class EcologyPhysicalContactOwnerTests(unittest.TestCase):
    def test_only_native_component_can_issue_contact_authority(self):
        iface = (SRC / "Public/World/OGEcologySourceProvider.h").read_text()
        contact = iface.split("class FOGEcologyPhysicalContactAuthority final", 1)[1]
        self.assertIn("private:\n    friend class UOGEcologyHarvestComponent;", contact)
        self.assertIn("const FOGEcologyPhysicalContactAuthority&", contact)
        harvest = (SRC / "Public/World/OGEcologyHarvest.h").read_text()
        self.assertIn("TryHarvest(const FHitResult& Hit)", harvest.split("private:", 1)[1])
        legacy = (SRC / "Public/World/OGStartingRegionPresentation.h").read_text()
        self.assertIn("CommitAuthorizedGate02SourceHarvest(", legacy.split("private:", 1)[1])
        self.assertIn("CommitAuthorizedGate02ItemHarvest(", legacy.split("private:", 1)[1])

    def test_real_view_and_motion_contact_mint_only_after_physical_validation(self):
        cpp = (SRC / "Private/World/OGEcologyHarvest.cpp").read_text()
        direct = cpp.split("bool UOGEcologyHarvestComponent::TryHarvest(", 1)[1].split(
            "void UOGEcologyHarvestComponent::OnSourceContact(", 1)[0]
        self.assertLess(direct.index("ResolveEcologyHit(Hit, Source"), direct.index("FOGEcologyPhysicalContactAuthority"))
        self.assertLess(direct.index("CanHarvest(*Definition"), direct.index("FOGEcologyPhysicalContactAuthority"))
        motion = cpp.split("void UOGEcologyHarvestComponent::OnSourceContact(", 1)[1]
        self.assertLess(motion.index("SweepSingleByChannel("), motion.index("FOGEcologyPhysicalContactAuthority"))
        self.assertLess(motion.index("Source == PendingSource"), motion.index("FOGEcologyPhysicalContactAuthority"))
        self.assertLess(motion.index("if (bContact)"), motion.index("CommitEcologyHarvest("))
        self.assertEqual(cpp.count("CommitEcologyHarvest("), 2)


if __name__ == "__main__":
    unittest.main()
