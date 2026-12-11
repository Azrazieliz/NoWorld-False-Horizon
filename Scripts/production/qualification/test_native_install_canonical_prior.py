"""Portable call-path fixture for authenticated native replacement commit custody."""
from pathlib import Path
import unittest

RUNTIME = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class NativeInstallCanonicalPrior(unittest.TestCase):
    def test_native_install_and_retained_restore_pass_the_exact_reviewed_prior(self):
        src = (RUNTIME / "OGLocallyInstalledPackageProvider.cpp").read_text()
        restore, install = src.split("::RestoreVerifiedRevision(", 1)[1].split("::InstallVerifiedPak(", 1)
        for body in (restore, install):
            self.assertIn("Package,Dependencies,Found?&Previous:nullptr,Error,RecheckWorldClaims)", body)

    def test_verified_dependency_replacement_rechecks_presence_and_prior_under_its_write_lock(self):
        src = (RUNTIME / "OGPackageManagerService.cpp").read_text()
        src = src.split("::RegisterPackageWithDependencies(", 1)[1].split("::SetDependency(", 1)[0]
        order=("Store.BeginTransaction(", "Store.TryReadContentPackageRecord(", "bFound!=(ExpectedPrior!=nullptr)",
               "MatchesStorageSource(*ExpectedPrior,Current)", "RegisterPackageInternal(", "Store.ClearPackageDependencies(")
        offsets=[src.index(marker) for marker in order]
        self.assertEqual(offsets, sorted(offsets))


if __name__ == "__main__":
    unittest.main()
