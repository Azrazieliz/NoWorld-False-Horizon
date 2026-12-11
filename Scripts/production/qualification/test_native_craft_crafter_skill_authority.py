"""Portable contract for authored exact Skill on a real crafting body."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NativeCraftCrafterSkillAuthority(unittest.TestCase):
    def test_exact_owned_crafter_and_causal_skill_not_roster_aggregate(self):
        src = (ROOT / "Objects/OGObjectActionService.cpp").read_text()
        craft = src.split("if (D.RequiredCrafterSkillId.IsValid())", 1)[1].split(
            "if (!D.RequiredRecipeDiscoveryId.IsEmpty())", 1)[0]
        self.assertIn("IsOwnedBodyAt(Crafter,C.CraftingManifestationId,C.RulerId,Tick)", craft)
        self.assertIn("Store.ListEntitySkills(C.CraftingManifestationId", craft)
        self.assertIn("Row.OwnerEntityId==C.CraftingManifestationId", craft)
        self.assertIn("ReadSkillStateAt(*Skill,D.RequiredCrafterSkillState,Tick", craft)
        self.assertIn("C.PracticingManifestationId!=C.CraftingManifestationId", craft)
        self.assertIn("Store.ListEquipmentBindings(C.CraftingManifestationId", src)
        self.assertIn("!CrafterEquipment.Contains(Item.ItemId)", src)

    def test_native_selection_and_replay_keep_same_crafter(self):
        session = (ROOT / "Runtime/OGGate12RulerSessionInventory.cpp").read_text()
        self.assertIn("Context.CraftingManifestationId=SelectedManifestationId", session)
        self.assertIn("Reviewed.Context.CraftingManifestationId!=SelectedManifestationId", session)
        src = (ROOT / "Objects/OGObjectActionService.cpp").read_text()
        self.assertIn('Receipt->TryGetStringField(TEXT("crafting_manifestation_id"),Crafter)', src)
        self.assertIn('Receipt->SetStringField(TEXT("crafting_skill_id"),D.RequiredCrafterSkillId.ToString())', src)
