"""Portable custody check for real physical ecology Dispatch access."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGGatheringDispatch.cpp"


class DispatchEcologySiteGateTests(unittest.TestCase):
    def test_exact_physical_site_is_required_before_extraction_or_population_read(self):
        cpp = SOURCE.read_text()
        body = cpp.split("bool SettleEcologyExtraction(", 1)[1]
        geometry = cpp.split("bool ReadAccessibleEcologyDispatchSite(", 1)[1].split(
            "bool SettleEcologyExtraction(", 1)[0]
        self.assertIn("Store.TryReadLocation(SiteId", geometry)
        for marker in ("Site.CreatedWorldTick > Tick", "Site.LatestGeometryWorldTick > Tick",
                       "Site.bPhysicallyAccessible"):
            self.assertIn(marker, geometry)
        physical = body.index("ReadAccessibleEcologyDispatchSite(Store, Plan.Origin")
        population = body.index("Source.RequirePopulationStateAt(Tick")
        effect = body.index("AcquireStowedItem(")
        self.assertLess(body.index("if (Unmet.IsEmpty())"), physical)
        self.assertLess(physical, population)
        self.assertIn("Unmet.IsEmpty() && (!Source.Read", body)
        self.assertLess(population, effect)

    def test_only_visible_surveyed_ecology_quotes_check_the_same_geometry(self):
        cpp = SOURCE.read_text()
        quote = cpp.split("bool FOGGatheringDispatch::PreviewParty(", 1)[1]
        source = quote.split("if (bPhysicalSource)", 1)[1]
        self.assertLess(source.index("if (!Out.bVisible) return true;"),
                        source.index("ReadAccessibleEcologyDispatchSite(Store, Definition.LocationId"))

    def test_abstract_bulk_is_not_reclassified_as_physical(self):
        cpp = SOURCE.read_text()
        call = cpp.split("const auto Resolver=[&]", 1)[1]
        self.assertIn("if (!Plan.Ecology.OriginalId.IsEmpty())", call)
        self.assertLess(call.index("SettleEcologyExtraction("), call.index("Saved gathering source"))


if __name__ == "__main__":
    unittest.main()
