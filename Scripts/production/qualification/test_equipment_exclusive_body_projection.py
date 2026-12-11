from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Runtime/OGFoundationCharacterRuntime.cpp"


class EquipmentExclusiveBodyProjectionTests(unittest.TestCase):
    def test_retained_stowed_and_worn_identity_cannot_supply_physical_projection(self):
        cpp = SOURCE.read_text(encoding="utf-8").split("::ProjectPhysicalState(", 1)[1]
        cpp = cpp.split("::Project(", 1)[0]
        unique = cpp.index("Store.TryReadEquipmentBindingByItem(")
        stowed = cpp.index("Store.ListContainerPlacementsForItem(Binding.ItemId,Stowed,Error)")
        conflict = cpp.index("if (!Stowed.IsEmpty())")
        add = cpp.index("P.Equipment.Add(Item)")
        self.assertEqual(sorted([unique, stowed, conflict, add]), [unique, stowed, conflict, add])
        self.assertNotIn("DeleteContainerContents", cpp)
