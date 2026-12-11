"""Portable contract: equip, unequip, and displacement share the physical clock."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class EquipmentPhysicalCustodyClock(unittest.TestCase):
    def test_both_changed_items_are_proved_and_stamped_before_receipt(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGOwnedEquipmentService.cpp").read_text(
            encoding="utf-8"
        )
        apply = src.split("bool FOGOwnedEquipmentService::Apply(", 1)[1]
        apply = apply.split("bool FOGOwnedEquipmentService::ProjectCombatUnit(", 1)[0]
        self.assertIn("PhysicalChanges.Add(Fresh.PreviousItem)", apply)
        self.assertIn("FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error)", apply)
        stamp = apply.index("History->SetStringField(FOGPhysicalItemStack::MutationTickField")
        self.assertLess(stamp, apply.index("Store.UpsertItemInstance(Item,Tick,Error)"))
        self.assertLess(apply.index("Store.UpsertItemInstance(Item,Tick,Error)"),
                        apply.index("AppendOwnedStatTransitionReceipt"))
