"""Portable source contract for optional generated geography bootstrapping."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SRC = (ROOT / "Source/OfflineGame/Private/World/OGStartingRegionPresentation.cpp").read_text()


class GeneratedGeographyAuthorityTests(unittest.TestCase):
    def test_reload_never_rewrites_existing_canonical_location(self):
        seed = SRC.split("void AOGStartingRegionGenerator::PersistCanonicalLocations(", 1)[1]
        self.assertIn("Store->TryReadLocation(Location.LocationId", seed)
        self.assertIn("if (bLocationFound) continue;", seed)
        self.assertIn("if (bIdentityFound)", seed)
        self.assertLess(seed.index("if (bLocationFound) continue;"), seed.index("Store->UpsertLocation(Location"))
        self.assertLess(seed.index("if (bIdentityFound)"), seed.index("Store->UpsertLocation(Location"))

    def test_only_missing_rows_are_seeded_as_one_local_transaction(self):
        seed = SRC.split("void AOGStartingRegionGenerator::PersistCanonicalLocations(", 1)[1].split(
            "\nvoid AOGStartingRegionGenerator::", 1)[0]
        self.assertLess(seed.index("Store->BeginTransaction("), seed.index("for (const FOGLocationRecord& Location"))
        self.assertIn("Store->RollbackTransaction(", seed)
        self.assertGreater(seed.index("Store->CommitTransaction("), seed.index("Store->UpsertLocation("))
        self.assertIn("if (!bGate02R1RegionSource)\n        PersistCanonicalLocations(Seed);", SRC)


if __name__ == "__main__":
    unittest.main()
