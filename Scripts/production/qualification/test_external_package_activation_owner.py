"""Portable call-path check for the installed package's activation owner."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class ExternalPackageActivationOwnerTests(unittest.TestCase):
    def test_external_activation_is_bound_to_the_verified_hosts_transaction(self):
        manager=(SOURCE/"Private/Runtime/OGPackageManagerService.cpp").read_text()
        common=manager.split("::ActivatePackageInternal(",1)[1].split("::DeactivatePackage(",1)[0]
        self.assertIn("IsExternalInstallation(Current) && !Verified",common)
        self.assertIn("Current.ManifestJson.Equals(Verified->ManifestJson",common)
        self.assertIn("Current.InstallUri.Equals(Verified->InstallUri",common)
        self.assertLess(common.index("Current.ContentHash.Equals(Verified->ContentHash"),common.index("SetContentPackageActivated"))
        verified=manager.split("::ActivateVerifiedPackage(",1)[1].split("::ActivatePackageInternal(",1)[0]
        self.assertIn("Store.IsWriteTransactionActive()",verified)
        header=(SOURCE/"Public/Runtime/OGPackageManagerService.h").read_text()
        self.assertIn("friend class FOGOptionalPackageHost",header.split("private:",1)[1])
        host=(SOURCE/"Private/Runtime/OGOptionalPackageHost.cpp").read_text()
        self.assertLess(host.index("Store.BeginTransaction(Error)"),host.index("Manager.ActivateVerifiedPackage(Record, Error)"))
        self.assertLess(host.index("Manager.ActivateVerifiedPackage(Record, Error)"),host.index("Store.CommitTransaction(Error)"))


if __name__ == "__main__":
    unittest.main()
