"""Portable call-path evidence for unique exact native World claims at commit."""
from pathlib import Path
import unittest

RUNTIME = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class NativeWorldLocationClaimCommit(unittest.TestCase):
    def test_exact_native_location_claims_rechecked_inside_writer_before_mutation(self):
        manager = (RUNTIME / "OGPackageManagerService.cpp").read_text()
        commit = manager.split("::RegisterPackageWithDependencies(", 1)[1].split("::SetDependency(", 1)[0]
        self.assertLess(commit.index("Store.BeginTransaction("),commit.index("RecheckWorldClaims(Error)"))
        self.assertLess(commit.index("RecheckWorldClaims(Error)"),commit.index("RegisterPackageInternal("))

    def test_both_real_native_writers_supply_same_authorized_location_check(self):
        provider = (RUNTIME / "OGLocallyInstalledPackageProvider.cpp").read_text()
        restore, install = provider.split("::RestoreVerifiedRevision(", 1)[1].split("::InstallVerifiedPak(", 1)
        for body in (restore, install):
            self.assertIn("return RequireUniqueWorldLocationClaims(Store,Root,Package.PackageId,Regions,Failure);", body)
            self.assertIn("Error,RecheckWorldClaims)", body)


if __name__ == "__main__":
    unittest.main()
