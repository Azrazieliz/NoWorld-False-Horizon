"""Portable call-path check for the optional real Pak/Director qualification source."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
FIXTURE = ROOT / "Scripts/production/content_validation/native/NoWorldContentUpdateRealPakTests.cpp"


class RealPackageScenarioDirectorWitnessTests(unittest.TestCase):
    def test_authored_map_fixture_preserves_opaque_install_and_native_revision_independence(self):
        text = FIXTURE.read_text(encoding="utf-8")
        proof = text.split("auto CheckAuthoredMapGrant=", 1)[1].split("auto CheckMap=", 1)[0]
        self.assertIn("FOGWorldRegionManifest::Parse(Pak.Expected.ManifestJson",proof)
        self.assertIn("AuthenticateExternalDeclaration(Record,Error)",proof)
        self.assertIn("if (!ReleaseId.IsValid()) return true",proof)
        self.assertLess(proof.index("IsPlayerVisible(Record,R->Store,R->Host.Get(),ReleaseTick-1)"),
                        proof.index("Director.ActivateDueContent"))
        self.assertIn("Director.ScheduleEligibleContent(Request,Schedule,Error)",proof)
        self.assertIn("!R->Host->IsMounted(Pak.Expected.PackageId)",proof)
        self.assertIn("CheckAuthoredMapGrant(W1,Map1,true)",text)
        self.assertIn("CheckAuthoredMapGrant(W2,Map2,true)",text)
        self.assertIn("CheckAuthoredMapGrant(W1,Map1,false)",text)
        self.assertIn("NOT actual gameplay level streaming",text)


if __name__ == "__main__":
    unittest.main()
