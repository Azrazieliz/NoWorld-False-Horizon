"""Portable call-path fixture for retained revisions after provider restart."""
from pathlib import Path
import unittest

PROVIDER = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGLocallyInstalledPackageProvider.cpp"


class RetainedNativeMountOwnership(unittest.TestCase):
    def test_retained_mount_also_requires_exact_verified_receipt_and_physical_path(self):
        source = PROVIDER.read_text()
        helper = source.split("bool HasMountedRetainedRevision(", 1)[1].split(
            "// Serialized form of the existing", 1)[0]
        self.assertIn("GetMountedPakFilenames(Mounted)", helper)
        self.assertIn("Id.Equals(PackageId.ToString(),ESearchCase::CaseSensitive)", helper)
        self.assertIn('ReceiptFile(Root,Native)', helper)
        self.assertIn('TEXT("move_previous_path")', helper)
        self.assertIn("FPaths::IsSamePath(MountedPath,Normalized)", helper)
        self.assertIn("HasNativeReceipt(Root,Native)", helper)

    def test_native_install_and_restore_cannot_replace_owner_before_proof(self):
        source = PROVIDER.read_text()
        restore, install = source.split("::RestoreVerifiedRevision(", 1)[1].split("::InstallVerifiedPak(", 1)
        self.assertLess(restore.index("HasMountedRetainedRevision(Root,Expected.PackageId)"),
                        restore.index("RegisterPackageWithDependencies("))
        self.assertLess(install.index("HasMountedRetainedRevision(Root,Expected.PackageId)"),
                        install.index("const FString PayloadDirectory"))


if __name__ == "__main__":
    unittest.main()
