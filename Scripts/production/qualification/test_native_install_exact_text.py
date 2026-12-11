"""Portable call-path check for case-exact native package receipt and leases."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class NativeInstallExactTextTests(unittest.TestCase):
    def test_receipt_and_resident_consumer_compare_actual_authored_text(self):
        provider = (SOURCE / "OGLocallyInstalledPackageProvider.cpp").read_text()
        self.assertIn("!Manifest.Equals(Package.ManifestJson,ESearchCase::CaseSensitive)", provider)
        self.assertIn("!Resolved.VerificationIdentity.Equals(Container.VerificationIdentity,ESearchCase::CaseSensitive)",provider)
        self.assertIn("!CurrentReceiptJson.Equals(OriginalReceiptJson,ESearchCase::CaseSensitive)",provider)
        host = (SOURCE / "OGOptionalPackageHost.cpp").read_text()
        self.assertEqual(host.count("!Existing->Record.ManifestJson.Equals(Record.ManifestJson,ESearchCase::CaseSensitive)"),2)
        self.assertEqual(host.count("!Existing->Record.InstallUri.Equals(Record.InstallUri,ESearchCase::CaseSensitive)"),2)
        self.assertIn("!Existing->Container.VerificationIdentity.Equals(Container.VerificationIdentity,ESearchCase::CaseSensitive)",host)


if __name__ == "__main__":
    unittest.main()
