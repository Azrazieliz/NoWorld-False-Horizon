"""Portable contract: physical stock availability includes condition and grade updates."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ItemConditionEffectiveTick(unittest.TestCase):
    def test_combat_condition_and_object_repair_enhancement_share_the_stock_clock(self):
        src = (ROOT / "Objects/OGObjectActionService.cpp").read_text(encoding="utf-8")
        self.assertEqual(src.count("History->SetStringField(FOGPhysicalItemStack::MutationTickField,LexToString(Tick))"), 2)
        runtime = (ROOT / "Runtime/OGFoundationCharacterRuntime.cpp").read_text(encoding="utf-8")
        mutation = runtime.split("bool FOGFoundationCharacterRuntime::ChangeDurability(", 1)[1]
        mutation = mutation.split("bool FOGFoundationCharacterRuntime::DamageEquipment(", 1)[0]
        self.assertIn("FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,bAvailable,Error)", mutation)
        self.assertLess(mutation.index("History->SetStringField(FOGPhysicalItemStack::MutationTickField"),
                        mutation.index("Store.UpsertItemInstance"))

    def test_shared_ecology_rejects_future_tool_condition_or_custody(self):
        src = (ROOT / "World/OGEcologyHarvest.cpp").read_text(encoding="utf-8")
        self.assertLess(src.index("FOGPhysicalItemStack::ReadAvailableAt(Tool,AsOfWorldTick"),
                        src.index("if (Condition.IsUsable())"))
