"""Portable call-path check for duplicate JSON keys at native package intake."""
import json
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NativePackageUnambiguousJsonTests(unittest.TestCase):
    def test_native_uses_existing_duplicate_field_check_before_receipt_and_admission(self):
        raw='{"dependencies":[],"dependencies":[{"package_id":"kit:sub","minimum_version":1}]}'
        self.assertEqual(len(json.loads(raw)["dependencies"]),1)  # Ordinary DOM silently admits one value.
        provider=(SOURCE/"Runtime/OGLocallyInstalledPackageProvider.cpp").read_text()
        for signature,expected in (
            ("bool ReadReceipt(", "ValidateUnambiguousJson(Json,Error)"),
            ("::Resolve(", "ValidateUnambiguousJson(Package.ManifestJson,Error)"),
            ("::InstallVerifiedPak(", "ValidateUnambiguousJson(Expected.ManifestJson,Error)"),
            ("::RestoreVerifiedRevision(", "ValidateUnambiguousJson(Expected.ManifestJson,Error)"),
        ):
            body=provider.split(signature,1)[1].split("\n}\n",1)[0]
            self.assertIn(expected,body)
        lib=(SOURCE/"Content/OGDefinitionLibrary.cpp").read_text()
        self.assertIn("Stack.Last().Keys.Contains(Name)",lib)
        self.assertIn("UOGDefinitionLibrary::ValidateUnambiguousJson",lib)


if __name__ == "__main__":
    unittest.main()
