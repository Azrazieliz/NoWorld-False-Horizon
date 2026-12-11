from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Runtime/OGFoundationCharacterRuntime.cpp"


class EquipmentExclusiveBodyProjectionTests(unittest.TestCase):
    def test_retained_stowed_and_worn_identity_cannot_supply_physical_projection(self):
        cpp = SOURCE.read_text(encoding="utf-8").split("::ProjectPhysicalState(", 1)[1]
        cpp = cpp.split("::Project(", 1)[0]
        self.assertLess(cpp.index("RequireExclusiveEquipmentClaim(Store,Binding,Error)"),
                        cpp.index("P.Equipment.Add(Item)"))
        stock = ROOT / "Source/OfflineGame/Private/World/OGPhysicalItemStack.cpp"
        proof = stock.read_text(encoding="utf-8").split("::RequireExclusiveEquipmentClaim(", 1)[1]
        proof = proof.split("::ReadAvailableAt(", 1)[0]
        unique = proof.index("Store.TryReadEquipmentBindingByItem(")
        stowed = proof.index("Store.ListContainerPlacementsForItem(Binding.ItemId,Stowed,Error)")
        conflict = proof.index("if (!Stowed.IsEmpty())")
        self.assertEqual(sorted([unique, stowed, conflict]), [unique, stowed, conflict])
        self.assertNotIn("DeleteContainerContents", proof)
