"""Portable call-path check for the Gacha playable-class package witness."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGStartingRegionPresentation.cpp"


class GachaPlayableSourceLeaseTests(unittest.TestCase):
    def test_exact_published_body_is_leased_before_synchronous_validation(self):
        text = SOURCE.read_text()
        body, callers = text.split("bool ValidateInstalledPlayableGachaPool(", 1)[1].split(
            "void AOGWorldPresentationHud::SetActiveGachaPresentation(", 1)
        self.assertIn("FOGOptionalPackageHost* Host", body)
        self.assertIn("&Published->Entries[0]!=Installed", body)
        self.assertIn('AcquireConsumer(TEXT("character_visual"),Pool.VersionId,Published,Host,OutError)', body)
        self.assertLess(body.index("ValidateAsset(ClassPath,OutError)"), body.index("LoadSynchronous()"))
        self.assertIn("FSoftObjectPath(Class)!=ClassPath", body)
        self.assertEqual(callers.count("ValidateInstalledPlayableGachaPool("), 3)
        self.assertIn("ValidateInstalledPlayableGachaPool(*Selected,Core->GetOptionalPackageHost(),Error)", callers)


if __name__ == "__main__":
    unittest.main()
