"""Portable call-path fixture for safely retiring an externally missing Pak."""
from pathlib import Path
import unittest

RUNTIME = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class MissingNativeMountRetirement(unittest.TestCase):
    def test_retirement_requires_existing_safety_then_positive_absence_if_unmount_fails(self):
        rhs = (RUNTIME / "OGOptionalPackageHost.cpp").read_text().split("::UnmountInternal(", 1)[1]
        rhs = rhs.split("::UnmountAll(", 1)[0]
        order = ["Entry->LeaseCount", "Callbacks.WithdrawContent(", "Callbacks.CanUnload(",
                 "!UnmountContainer(Entry->Container.Filename)",
                 "!Callbacks.ConfirmsPhysicalMountAbsent(Id,Entry->Container.Filename)",
                 "Callbacks.DidUnmount(Id)", "Mounted.Remove(Id)"]
        positions = [rhs.index(marker) for marker in order]
        self.assertEqual(positions, sorted(positions))

    def test_production_does_not_infer_absence_from_an_unavailable_engine_or_ownership(self):
        source = (RUNTIME / "OGLocallyInstalledPackageProvider.cpp").read_text()
        witness = source.split("Result.ConfirmsPhysicalMountAbsent=", 1)[1].split(
            "Result.ValidateAssetAccess=", 1)[0]
        for marker in ("Residency.Find(Id)", "!Backend", "(*Existing)->Filename,Filename",
                       "Backend->GetMountedPakFilenames(Mounted)", "return !Mounted.ContainsByPredicate"):
            self.assertIn(marker, witness)


if __name__ == "__main__":
    unittest.main()
