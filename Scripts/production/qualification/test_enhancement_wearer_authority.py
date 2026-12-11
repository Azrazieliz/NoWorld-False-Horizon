"""Portable source contract for enhanced equipment's exact live slot."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class EnhancementWearerAuthority(unittest.TestCase):
    def test_equipped_enhancement_proves_exact_current_wearer_and_slot(self):
        src = (ROOT / "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp").read_text(
            encoding="utf-8"
        )
        check = src.split("if (Equipped.Contains(Item->ItemId))", 1)[1]
        check = check.split("TSet<FOGEntityId> PractitionerEquipment;", 1)[0]
        for requirement in (
            "TryReadEquipmentBindingByItem(Item->ItemId",
            "TryReadCharacterManifestation(Binding.WearerEntityId",
            "IsOwnedBodyAt(Wearer,Binding.WearerEntityId,C.RulerId,Tick)",
            "Item->OwnerEntityId==Wearer.ManifestationId",
            "Equipment.FindRule(Wearer,Binding.SlotId,Enhanced)",
        ):
            self.assertIn(requirement, check)
        self.assertNotIn("ListCharacterManifestationsByOwner", check)
        shared = src.split("bool IsOwnedBodyAt(", 1)[1].split("bool OwnedItems(", 1)[0]
        self.assertIn("Copy.ManifestationId==Body", shared)
        self.assertIn("Copy.OwningRulerId==Ruler", shared)
        self.assertIn("Copy.IsLiveLifecycle()", shared)
