"""Portable guard: physical Craft consumes the same canonical facility state as Projects."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"

class ObjectOperationalFacilityCustodyTests(unittest.TestCase):
    def test_exact_authoring_and_quote_bind_independent_facility(self):
        definition = (SRC / "Private/Objects/OGObjectActionDefinition.cpp").read_text()
        self.assertIn("RequiredOperationalFacilityId.IsValid() && !RequiredCraftFacilityLocationId.IsValid()",definition)
        self.assertIn('AppendObjectDefinitionPart(S,RequiredOperationalFacilityId.ToString())',definition)
        service = (SRC / "Private/Objects/OGObjectActionService.cpp").read_text()
        preview = service.split("::Preview(",1)[1]
        self.assertIn("FOGProjectService::ReadOperationalFacilityAt(Store,D.RequiredOperationalFacilityId",preview)
        self.assertIn("Site.LocationId,Tick,Operational,Receipt,Error",preview)
        self.assertIn("Out.OperationalFacilityReceiptId=Receipt",preview)
        self.assertIn("AppendObjectServicePart(Quote,Out.OperationalFacilityReceiptId.ToString())",preview)
        self.assertIn("Fresh.ConfirmationToken!=Reviewed.ConfirmationToken",service)
        self.assertIn('TEXT("operational_facility_receipt_id"),Fresh.OperationalFacilityReceiptId.ToString()',service)
        native = (SRC / "Private/Tests/OGObjectActionRuntimeTests.cpp").read_text()
        self.assertIn("Merchant presence cannot replace an explicitly required commissioned facility",native)
