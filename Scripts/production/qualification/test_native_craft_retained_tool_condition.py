"""Portable contract: a retained crafting tool is operable, not just owned."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp").read_text()


class NativeCraftRetainedToolCondition(unittest.TestCase):
    def test_explicit_craft_tools_use_same_condition_as_practice_before_selection(self):
        selects = SOURCE.split("TMap<FOGEntityId,int64> ReservedUnits;", 1)[1]
        self.assertIn("const bool CraftTool=D.Kind==EOGObjectActionKind::Craft", selects)
        self.assertIn("Input.Disposition==EOGObjectInputDisposition::Retain", selects)
        self.assertIn("if (PracticeTool || CraftTool)", selects)
        self.assertLess(selects.index("if (!Durability.IsUsable()) continue;"), selects.index("Matches.Add(&Item)"))
        self.assertIn("ItemQuote(Quote,Item)", selects)

    def test_apply_rechecks_condition_before_wallet_or_physical_mutation(self):
        apply = SOURCE.split("bool FOGObjectActionService::ApplyImpl(", 1)[1]
        self.assertLess(apply.index("Preview(D,Reviewed.Context,Tick,Fresh,Error)"),
                        apply.index("Store.SetResourceBalance"))
        self.assertLess(apply.index("Preview(D,Reviewed.Context,Tick,Fresh,Error)"),
                        apply.index("FOGPhysicalItemStack::Take"))
