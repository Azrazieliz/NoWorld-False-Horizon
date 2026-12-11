"""Portable parity guard for the native authenticated Director binding parser."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]


class DirectorWorldBindingExactTests(unittest.TestCase):
    def test_native_binding_uses_same_explicit_ascii_alphabet_as_portable(self):
        portable = (ROOT / "Scripts/production/content_validation/scripts/validate.py").read_text()
        validator = re.search(r"^ID = re.compile\(r'([^']+)'\)$", portable, re.M)
        self.assertIsNotNone(validator)
        pattern = re.compile(validator.group(1))
        for value in ("core:release.terrace", "kit_8:maps/terrace-release"):
            self.assertIsNotNone(pattern.fullmatch(value))
        for value in ("core:release.étage", "kít:map", "core:release:terrace", "core:release.Map"):
            self.assertIsNone(pattern.fullmatch(value))
        native = (ROOT / "Source/OfflineGame/Private/World/OGWorldRegionManifest.cpp").read_text()
        exact = native.split("bool IsDirectorBindingToken(", 1)[1].split("bool FOGWorldRegionManifest::Parse", 1)[0]
        self.assertIn("C>=TEXT('a') && C<=TEXT('z')", exact)
        self.assertIn("C>=TEXT('0') && C<=TEXT('9')", exact)
        self.assertIn("!IsDirectorBindingToken(Id)", native)
        self.assertNotIn("IsAlnum", exact)


if __name__ == "__main__":
    unittest.main()
