"""Portable source checks for exact physical development costs."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Progression/OGCharacterDevelopmentService.cpp"


class DevelopmentPhysicalQuoteTests(unittest.TestCase):
    def test_equipment_required_for_route_must_be_only_worn_and_available_at_action(self):
        text = SOURCE.read_text(encoding="utf-8")
        proof = text.split("for (const auto& Need : Definition.RequiredEquipment)", 1)[1]
        proof = proof.split("bool AddStatGrants(", 1)[0]
        self.assertIn("Item.EvolutionStateJson,LexToString(Item.CreatedWorldTick),Item.HistoryStateJson", proof)
        markers = ("Store.TryReadEquipmentBindingByItem(Item.ItemId,",
                   "Store.ListContainerPlacementsForItem(Item.ItemId,Stowed,Error)",
                   "ReadAvailableAt(Item,AsOfWorldTick.GetValue(),bAvailable,Error)",
                   "if (!Stowed.IsEmpty() || !bAvailable)", "FOGItemDurabilityState::Read(")
        positions = [proof.index(marker) for marker in markers]
        self.assertEqual(positions, sorted(positions))
        self.assertIn("Out.MissingRequirements.Add(Need.DisplayName)",
                      proof[positions[3]:positions[4]])

    def test_selected_physical_custody_is_part_of_fresh_confirmation(self):
        text = SOURCE.read_text(encoding="utf-8")
        preview = text.split("bool PreviewItemCosts(", 1)[1].split(
            "bool FOGCharacterDevelopmentService::Preview(", 1)[0]
        for condition in ("Store.TryReadEquipmentBindingByItem(Item.ItemId,", "FOGPhysicalItemStack::Read(Store,Item,Placement,Error)",
                          "FingerprintPart(Token, Placement.ContainerId.ToString())",
                          "FingerprintPart(Token, LexToString(Placement.Amount))"):
            self.assertIn(condition, preview)
        apply = text.split("bool FOGCharacterDevelopmentService::Apply(", 1)[1]
        self.assertLess(apply.index("Quote.ConfirmationToken != Token"), apply.index("Store.DeleteContainerContentsForItem("))
        self.assertIn('Change->SetStringField(TEXT("units_exact"),LexToString(Placement.Amount))', apply)


if __name__ == "__main__":
    unittest.main()
