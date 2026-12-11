"""Portable contract for a private, role-based item history projection."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NativeOwnedItemChronicle(unittest.TestCase):
    def test_only_exact_item_roles_and_owned_as_of_ledger(self):
        src = (ROOT / "Runtime/OGGate12RulerSessionInventory.cpp").read_text()
        self.assertIn("Event.RelatedEntities.Contains(ItemId)", src)
        self.assertIn('Equals(TEXT("previous_item_id"))', src)
        self.assertIn('Includes(Payload,TEXT("created_item_ids"))', src)
        self.assertIn('Includes(Row,TEXT("received_item_ids"))', src)
        history = src.split("bool UOGGate12RulerSessionSubsystem::ReadOwnedItemChronicle(", 1)[1]
        self.assertLess(history.index("Owner.OwningRulerId!=BoundRulerId"), history.index("ListWorldEventsPage(ItemId"))
        self.assertIn("Event.WorldTick>Tick", history)

    def test_real_native_item_view_uses_ledger_and_displacement_is_indexed(self):
        ui = (ROOT / "UI/OGGate12NativeRulerInventory.cpp").read_text()
        self.assertIn("Session->ReadOwnedItemChronicle(Selected->Item.ItemId", ui)
        self.assertNotIn("Selected->Item.HistoryStateJson", ui)
        equipment = (ROOT / "World/OGOwnedEquipmentService.cpp").read_text()
        self.assertIn("Event.RelatedEntities.AddUnique(Fresh.PreviousItem.ItemId)", equipment)
