"""Portable contract for authored exact Skill on a real crafting body."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NativeCraftCrafterSkillAuthority(unittest.TestCase):
    def test_exact_owned_crafter_and_causal_skill_not_roster_aggregate(self):
        src = (ROOT / "Objects/OGObjectActionService.cpp").read_text()
        craft = src.split("if (D.RequiredCrafterSkillId.IsValid())", 1)[1].split(
            "if (!D.RequiredRecipeDiscoveryId.IsEmpty())", 1)[0]
        self.assertIn('C.RulerId,C.CraftingManifestationId,Tick,TEXT("project"),Commandable,Error', craft)
        self.assertIn("if (!Commandable && !CommissionedWorker(Store,D,C,Work,Tick,Commandable,Error)) return false;", craft)
        self.assertLess(craft.index("if (!Commandable ||"), craft.index("Store.ListEntitySkills("))
        commission = src.split("bool CommissionedWorker(", 1)[1].split("bool OwnedItems(", 1)[0]
        self.assertIn("C.CraftingManifestationId!=Counterparty", commission)
        self.assertIn("ReadIndividual(Counterparty,Tick,Actual,Error)", commission)
        self.assertIn("Allowed=Actual.bAvailable", commission)
        self.assertIn("Store.ListEntitySkills(C.CraftingManifestationId", craft)
        self.assertIn("Row.OwnerEntityId==C.CraftingManifestationId", craft)
        self.assertIn("ReadSkillStateAt(*Skill,D.RequiredCrafterSkillState,Tick", craft)
        self.assertIn("C.PracticingManifestationId!=C.CraftingManifestationId", craft)
        self.assertIn("Store.ListEquipmentBindings(C.CraftingManifestationId", src)
        self.assertIn("!CrafterEquipment.Contains(Item.ItemId)", src)

    def test_native_selection_and_replay_keep_same_crafter(self):
        session = (ROOT / "Runtime/OGGate12RulerSessionInventory.cpp").read_text()
        self.assertIn("Context.CraftingManifestationId=SelectedManifestationId", session)
        self.assertIn("const auto Crafter=Definition->bCounterpartyPerformsWork?Reviewed.Context.CounterpartyId:Recipient;", session)
        self.assertIn("Reviewed.Context.CraftingManifestationId!=Crafter", session)
        self.assertIn("Context.CraftingManifestationId=Counterparty", session)
        src = (ROOT / "Objects/OGObjectActionService.cpp").read_text()
        self.assertIn('Receipt->TryGetStringField(TEXT("crafting_manifestation_id"),Crafter)', src)
        self.assertIn('Receipt->SetStringField(TEXT("crafting_skill_id"),D.RequiredCrafterSkillId.ToString())', src)
