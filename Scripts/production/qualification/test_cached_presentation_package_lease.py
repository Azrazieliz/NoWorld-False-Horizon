"""Portable call-path fixture for live presentation cache lease proofs."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class CachedPresentationPackageLease(unittest.TestCase):
    def test_existing_object_does_not_replace_exact_package_lease(self):
        source = (SOURCE / "Runtime/OGOptionalAssetRuntime.cpp").read_text()
        body = source.split("::ValidateResident(", 1)[1].split("::Release(", 1)[0]
        self.assertIn("Resident->Get()!=Asset", body)
        self.assertIn("Lease.PackageId==Ref.PackageId", body)
        self.assertIn("Match->ContainerLease.IsValid()", body)
        self.assertIn("const FGuid Witness=Match->ContainerLease", body)
        self.assertIn("ValidateAssetAccess(Witness,Ref.AssetPath,Reason)", body)
        self.assertIn("Lease.ContainerLease==Witness", body)

    def test_live_character_and_interaction_cache_hits_recheck_lease(self):
        for file, guard, return_path in (
            ("Runtime/OGCanonicalCharacterPresentation.cpp", "Assets.ValidateResident(RootedRef", "return Cached;"),
            ("Interaction/OGSystemicInteractionRuntime.cpp", "OptionalAssets.ValidateResident(Reference", "Asset=Cached;"),
        ):
            with self.subTest(file=file):
                source = (SOURCE / file).read_text()
                self.assertLess(source.index(guard), source.index(return_path))


if __name__ == "__main__":
    unittest.main()
