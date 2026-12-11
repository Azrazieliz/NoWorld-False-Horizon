from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Characters/OGCharacterConstitution.cpp"


class ConstitutionActiveVersionChronologyTests(unittest.TestCase):
    def test_scoped_body_qualifies_acquisition_and_both_lifetime_version_producers(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        proof = cpp.split("bool RequireObservableOwnedBody(", 1)[1]
        proof = proof.split("FOGConstitutionSkillObserver ObserveSkillAt(", 1)[0]
        self.assertIn("!Copy.IsLiveLifecycle()", proof)
        self.assertIn("Copy.AcquisitionWorldTick>Tick", proof)
        self.assertIn('Copy.ManifestationId,TEXT("character.version_transition"),false,1', proof)
        self.assertIn("LatestVersion[0].WorldTick>Tick", proof)
        self.assertIn("ListCharacterConvergencesByIdentity(Copy.IdentityId,Convergences,Error)", proof)
        self.assertIn("Row.ResultManifestationId==Copy.ManifestationId && Row.WorldTick>Tick", proof)
        self.assertIn("AsOfWorldTick.IsSet() && Physical.bHasManifestation", cpp)
        self.assertLess(cpp.index("RequireObservableOwnedBody(Store,Physical.Manifestation"),
                        cpp.index("UOGSystemBindingComponent::ResolveCanonicalProfile("))
