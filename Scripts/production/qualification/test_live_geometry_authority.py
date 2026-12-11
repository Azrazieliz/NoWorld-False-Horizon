"""Portable source contract for time-scoped canonical Location geometry."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class LiveGeometryAuthorityTests(unittest.TestCase):
    def test_exact_geometry_write_is_stamped_and_stale_changes_reject(self):
        src = (ROOT / "Persistence/OGSQLiteWorldStore.World.cpp").read_text()
        writer = src.split("bool FOGSQLiteWorldStore::UpsertLocation(", 1)[1].split(
            "bool FOGSQLiteWorldStore::TryReadLocation(", 1)[0]
        self.assertIn("CreatedWorldTick < Prior.LatestGeometryWorldTick", writer)
        self.assertLess(writer.index("CreatedWorldTick < Prior.LatestGeometryWorldTick"),
                        writer.index("if (!UpsertEntity("))
        self.assertIn('TEXT("geometry_written_world_tick_exact"), LexToString(CreatedWorldTick)', writer)
        reader = src.split("bool FOGSQLiteWorldStore::TryReadLocation(", 1)[1]
        self.assertIn("OutLocation.LatestGeometryWorldTick = OutLocation.CreatedWorldTick", reader)
        self.assertIn("Exact != LexToString(Written)", reader)

    def test_map_admission_navigation_and_ecology_use_same_floor(self):
        packaged = (ROOT / "World/OGPackagedWorldSubsystem.cpp").read_text()
        self.assertEqual(packaged.count("Location.LatestGeometryWorldTick>WorldTick"), 2)
        body = (ROOT / "Runtime/OGFoundationWorldSimulationRuntime.cpp").read_text()
        self.assertIn("Location.LatestGeometryWorldTick > Tick", body)
        ecology = (ROOT / "World/OGPackagedEcologySource.cpp").read_text()
        self.assertIn("Place.LatestGeometryWorldTick>Tick", ecology)
        self.assertIn("Place.LatestGeometryWorldTick<=Core->GetCanonicalWorldTick()", ecology)


if __name__ == "__main__":
    unittest.main()
