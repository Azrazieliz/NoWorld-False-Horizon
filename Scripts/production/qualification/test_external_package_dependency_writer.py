"""Portable call-path check for the external dependency declaration owner."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class ExternalPackageDependencyWriterTests(unittest.TestCase):
    def test_only_native_installer_replaces_external_manifest_edges(self):
        manager=(SOURCE/"Private/Runtime/OGPackageManagerService.cpp").read_text()
        header=(SOURCE/"Public/Runtime/OGPackageManagerService.h").read_text()
        public,private=header.split("private:",1)
        self.assertNotIn("RegisterPackageWithDependencies",public)
        self.assertIn("friend class FOGLocallyInstalledPackageProvider;",private)
        self.assertIn("RegisterPackageWithDependencies",private)
        setter=manager.split("::SetDependency(",1)[1].split("::MovePackageStorage(",1)[0]
        self.assertLess(setter.index("TryReadContentPackageRecord(Dependency.PackageId"),setter.index("Store.UpsertPackageDependency"))
        self.assertLess(setter.index("IsExternalInstallation(Owner)"),setter.index("Store.UpsertPackageDependency"))
        self.assertIn("Store.RollbackTransaction",setter)
        provider=(SOURCE/"Private/Runtime/OGLocallyInstalledPackageProvider.cpp").read_text()
        self.assertEqual(provider.count("Package,Dependencies,Found?&Previous:nullptr,Error,RecheckWorldClaims"),2)
        self.assertIn("VerifyTrustedDependencies(Store,P,E,true)",provider)


if __name__ == "__main__":
    unittest.main()
