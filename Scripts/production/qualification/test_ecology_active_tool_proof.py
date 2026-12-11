"""Portable wiring guard for the shared physical harvest tool/skill premise."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class EcologyActiveToolProofTests(unittest.TestCase):
    def test_require_exact_usable_equipped_tool_and_effective_learned_skill(self):
        text = (WORLD / "OGEcologyHarvest.cpp").read_text(encoding="utf-8")
        proof = text.split("bool UOGEcologyHarvestDefinition::ReadQualification(",1)[1]
        for marker in ("Store.TryReadEquipmentBindingByItem(Tool.ItemId", "Exact.WearerEntityId!=Unit",
                       "Exact.SlotId!=Binding.SlotId", "Exact.StateJson!=Binding.StateJson",
                       "FOGItemDurabilityState::Read(Tool.DurabilityStateJson,Condition,Error)", "Condition.IsUsable()",
                       "Row.OwnerEntityId == Unit", "*Skill, RequiredSkillState, AsOfWorldTick, bQualified, Error"):
            self.assertIn(marker,proof)
        self.assertIn("ControlledUnit, Core->GetCanonicalWorldTick(), Unmet",text)
        packaged = (WORLD / "OGPackagedEcologySource.cpp").read_text(encoding="utf-8")
        self.assertIn("Rule.ReadQualification(Store,Ruler,Unit,Tick,Unmet,Error)",packaged)
        dispatch = (WORLD / "OGGatheringDispatch.cpp").read_text(encoding="utf-8")
        self.assertIn("Participant, Order.ResolveWorldTick, Unmet, Error",dispatch)
        self.assertIn("Participants[0], Tick, Out.Reason, Error",dispatch)


if __name__ == "__main__":
    unittest.main()
