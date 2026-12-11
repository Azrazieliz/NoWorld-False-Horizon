"""Portable call-path check for replacing a ready external package record."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class ExternalInstalledRecordReplaceOwnerTests(unittest.TestCase):
    def test_registration_cannot_displace_a_ready_external_native_revision(self):
        manager=(SOURCE/"OGPackageManagerService.cpp").read_text()
        public,internal=manager.split("::RegisterPackage(",1)[1].split("::RegisterPackageInternal(",1)
        self.assertIn("RegisterPackageInternal(Package,false,OutError)",public)
        guard=internal.split("::RegisterPackageWithDependencies(",1)[0]
        self.assertIn("Prior.bInstalled && Prior.bValidated && IsExternalInstallation(Prior)",guard)
        self.assertIn("!bVerifiedRevision",guard)
        self.assertLess(guard.index("IsExternalInstallation(Prior)"),guard.index("Store.UpsertContentPackageRecord"))
        self.assertIn("MayInvalidateActivation(Prior,false,OutError)",guard)
        self.assertIn("RegisterPackageInternal(Package,true,Error)",internal)
        provider=(SOURCE/"OGLocallyInstalledPackageProvider.cpp").read_text()
        self.assertEqual(provider.count("Package,Dependencies,Found?&Previous:nullptr,Error,RecheckWorldClaims"),2)


if __name__ == "__main__":
    unittest.main()
