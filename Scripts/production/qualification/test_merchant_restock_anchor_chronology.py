"""Portable source contract for time-qualified merchant route endpoint proof."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Objects/OGMerchantRestock.cpp"


class MerchantRestockAnchorChronologyTests(unittest.TestCase):
    def test_both_endpoints_use_presence_committed_at_or_before_delivery(self):
        source = SOURCE.read_text(encoding="utf-8")
        helper = source.split("bool ReadAnchoredAt(", 1)[1].split("bool ReadDeliveryTick(", 1)[0]
        self.assertIn("Presence.UpdatedWorldTick <= DeliveryTick", helper)
        self.assertIn("Presence.EntityId==Actor", helper)
        self.assertIn("Presence.UpdatedWorldTick>=0", helper)
        self.assertIn("ReadAnchoredAt(Store,Rule.SupplierId,Route.OriginLocationId,Tick,AtOrigin,Error)", source)
        self.assertIn("ReadAnchoredAt(Store,Merchant,Route.DestinationLocationId,Tick,AtDestination,Error)", source)
        self.assertLess(source.index("if (!AtOrigin || !AtDestination) continue;"),
                        source.index("FOGCivilizationLogisticsService(Store).StartShipment("))
        self.assertIn("if (Actor==Location) { At=true; return true; }", helper)

    def test_physical_location_authority_also_gates_direct_site_alias(self):
        source = SOURCE.read_text(encoding="utf-8")
        helper = source.split("bool ReadAnchoredAt(", 1)[1].split("bool HasMatchingDeliveryReceipt(", 1)[0]
        self.assertIn("Store.TryReadLocation(Location,bSiteFound,Site,Error)", helper)
        gate = "!bSiteFound || Site.LatestGeometryWorldTick>DeliveryTick || !Site.bPhysicallyAccessible"
        self.assertLess(helper.index(gate), helper.index("if (Actor==Location)"))
        self.assertLess(helper.index(gate), helper.index("Store.TryReadWorldPresence("))



if __name__ == "__main__":
    unittest.main()
