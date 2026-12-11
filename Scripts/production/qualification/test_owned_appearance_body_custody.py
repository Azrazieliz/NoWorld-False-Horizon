"""Source-only assertions for the canonical acquired-body appearance boundary."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = (ROOT / "Source/OfflineGame/Private/Characters/OGCharacterAppearanceComponent.cpp").read_text()


def section(name, after):
    return SOURCE.split(f"UOGCharacterAppearanceComponent::{name}(", 1)[1].split(
        f"UOGCharacterAppearanceComponent::{after}(", 1)[0]


class OwnedAppearanceCustodyTests(unittest.TestCase):
    def test_selected_body_is_committed_acquired_exact_and_typed(self):
        proof = section("ReadLiveCanonicalBody", "ReadCanonicalWardrobe")
        for token in ("Store->IsWriteTransactionActive()", 'Kind != TEXT("character_manifestation")',
                      "Record.OwningRulerId != Binding.Ruler", "Record.IdentityId != Binding.Identity",
                      "Record.ActiveVersionId != Binding.Version", "!Record.IsLiveLifecycle()",
                      "Record.AcquisitionWorldTick > WorldTick"):
            self.assertIn(token, proof)
        self.assertIn("Store->TryReadEntity(Binding.Manifestation", proof)

    def test_native_owned_asset_resolution_and_refresh_share_the_same_body_proof(self):
        bind = section("BindOwnedManifestation", "ReleaseOwnedManifestation")
        self.assertLess(bind.index("ReadLiveCanonicalBody"), bind.index("FindDefinition("))
        wardrobe = section("ReadCanonicalWardrobe", "BindOwnedManifestation")
        self.assertLess(wardrobe.index("ReadLiveCanonicalBody"), wardrobe.index("TryReadManifestationPresentationState"))
        active = section("MatchesOwnedManifestation", "InstallAppearance")
        self.assertIn("ReadCanonicalWardrobe(OwnedBinding", active)


if __name__ == "__main__":
    unittest.main()
