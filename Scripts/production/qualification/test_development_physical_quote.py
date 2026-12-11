"""Portable source checks for exact physical development costs."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Progression/OGCharacterDevelopmentService.cpp"


class DevelopmentPhysicalQuoteTests(unittest.TestCase):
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
