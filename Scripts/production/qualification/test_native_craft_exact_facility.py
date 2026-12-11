"""Portable contract for existing canonical station/offer-backed crafting."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NativeCraftExactFacility(unittest.TestCase):
    def test_only_explicit_physical_craft_facilities_extend_the_definition(self):
        src = (ROOT / "Private/Objects/OGObjectActionDefinition.cpp").read_text()
        self.assertIn("Kind!=EOGObjectActionKind::Craft || CounterpartyEntityKind.IsNone()", src)
        self.assertIn("if (RequiredCraftFacilityLocationId.IsValid())", src)
        self.assertIn("AppendObjectDefinitionPart(S,RequiredCraftFacilityLocationId.ToString())", src)

    def test_exact_station_location_is_rechecked_before_payment_and_retained(self):
        src = (ROOT / "Private/Objects/OGObjectActionService.cpp").read_text()
        preview = src.split("bool FOGObjectActionService::Preview(", 1)[1].split(
            "bool FOGObjectActionService::Apply(", 1)[0]
        for marker in ("TryReadWorldPresence(C.CounterpartyId", "TryReadLocation(D.RequiredCraftFacilityLocationId",
                       "Presence.LocationId!=D.RequiredCraftFacilityLocationId", "Presence.UpdatedWorldTick>Tick",
                       "Site.LatestGeometryWorldTick>Tick", "!Site.bPhysicallyAccessible"):
            self.assertIn(marker, preview)
        apply = src.split("bool FOGObjectActionService::ApplyImpl(", 1)[1]
        self.assertLess(apply.index("Preview(D,Reviewed.Context,Tick,Fresh,Error)"), apply.index("Store.SetResourceBalance"))
        self.assertIn('Receipt->SetStringField(TEXT("craft_facility_location_id"),Fresh.CraftFacilityLocationId.ToString())', apply)
