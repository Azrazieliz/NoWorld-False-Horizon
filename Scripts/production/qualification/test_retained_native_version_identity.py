"""Portable call-path evidence for immutable native version identity after rollback."""
from pathlib import Path
import unittest

PROVIDER = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGLocallyInstalledPackageProvider.cpp"


class RetainedNativeVersionIdentity(unittest.TestCase):
    def test_only_exact_native_receipts_can_veto_reused_version(self):
        source = PROVIDER.read_text()
        helper = source.split("bool HasConflictingRetainedVersion(", 1)[1].split(
            "\nFString SerializeReceipt(", 1)[0]
        for criterion in ("FindFiles(", "ValidateUnambiguousJson", "Version!=Requested.Version",
                          "Id.Equals(Requested.PackageId.ToString(),ESearchCase::CaseSensitive)",
                          "Requested.ContentHash", "ReceiptFile(Root,Native)", "HasNativeReceipt(Root,Native)"):
            self.assertIn(criterion, helper)

    def test_fresh_install_checks_retained_identity_without_disabling_exact_rollback(self):
        source = PROVIDER.read_text()
        restore, install = source.split("::RestoreVerifiedRevision(", 1)[1].split("::InstallVerifiedPak(", 1)
        self.assertNotIn("HasConflictingRetainedVersion(", restore)
        self.assertLess(install.index("HasConflictingRetainedVersion(Root,ReceiptIdentity)"),
                        install.index("const FString PayloadDirectory"))


if __name__ == "__main__":
    unittest.main()
