"""Portable contract: active resident trade needs the canonical live World body."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class NativeTradeResidentPresence(unittest.TestCase):
    def test_registered_source_is_not_enough_when_the_resident_is_absent(self):
        src = (ROOT / "Source/OfflineGame/Private/Objects/OGObjectOfferDefinition.cpp").read_text(
            encoding="utf-8"
        )
        check = src.split("bool UOGObjectOfferDefinitionReceiver::ReadActiveWorldOfferLease(", 1)[1]
        check = check.split("bool UOGObjectOfferDefinitionReceiver::HasActiveWorldOfferAction(", 1)[0]
        self.assertIn("Source->IsHidden()", check)
        self.assertIn("Source->FindComponentByClass<UOGWorldSimulationReceiver>()", check)
        self.assertIn("Body && !Body->IsControlledPresence()", check)
        self.assertIn("Body->TryReadResidentNpcPresence(Resident,Error)", check)
        self.assertLess(check.index("Resident.EntityId != Counterparty"), check.index("OutLease = ActiveWorldOfferLease"))

    def test_restock_only_precedes_opening_for_the_same_admitted_source(self):
        src = (ROOT / "Source/OfflineGame/Private/Objects/OGObjectOfferDefinition.cpp").read_text(
            encoding="utf-8"
        )
        opening = src.split("bool UOGObjectOfferDefinitionReceiver::OpenFromWorldInteraction(", 1)[1]
        self.assertLess(opening.index("ReadActiveWorldOfferLease(Counterparty,Lease)"), opening.index(".RestockOffers("))
        self.assertIn("AfterRestock!=Lease", opening)
        self.assertIn("ShowNativeObjectOffers(Counterparty, this, Error)", opening)
