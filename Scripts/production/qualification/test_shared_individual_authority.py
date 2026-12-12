"""Retained typed individual and contract custody at the actual action tick."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class SharedIndividualAuthorityTests(unittest.TestCase):
    def test_exact_manifestation_row_cannot_be_substituted_or_fall_back_to_contract(self):
        src = (WORLD / "OGCharacterWorldLifeExecution.cpp").read_text()
        read = src.split("::ReadIndividual(", 1)[1].split("::BuildIndividualFacts(", 1)[0]
        self.assertIn("!Found || !CharacterKind(Out.EntityKind)", read)
        self.assertIn('Entity->HasField(TEXT("diagnosticFixture"))', read)
        self.assertLess(read.index("Copy.ManifestationId!=EntityId"), read.index("Out.ContractRulerId=Copy.OwningRulerId"))
        self.assertIn('!Found && Out.EntityKind==TEXT("character_manifestation")', read)
        self.assertIn("Copy.IsLiveLifecycle() && Copy.AcquisitionWorldTick>=0 && Copy.AcquisitionWorldTick<=WorldTick", read)
        manage = src.split("::CanManageIndividual(", 1)[1].split("::ListContractIndividuals(", 1)[0]
        self.assertLess(manage.index("ReadIndividual(EntityId,WorldTick,View,OutError)"), manage.index("RulerId==EntityId || View.ContractRulerId==RulerId"))
        for gate in ("Copy.ManifestationId!=EntityId", "!Copy.IsLiveLifecycle()", "Copy.AcquisitionWorldTick<0", "Copy.AcquisitionWorldTick>WorldTick"):
            self.assertLess(manage.index(gate), manage.index("RulerId==EntityId || View.ContractRulerId==RulerId"))
        self.assertIn("ListContractRulers(RulerId,WorldTick,Permission,Owners,OutError)", manage)
        self.assertIn("bOutAllowed=Owners.Contains(View.ContractRulerId)", manage)

    def test_command_is_management_plus_live_individual_availability(self):
        src = (WORLD / "OGCharacterWorldLifeExecution.cpp").read_text()
        command = src.split("::CanCommandIndividual(", 1)[1].split("::CanManageIndividual(", 1)[0]
        self.assertLess(command.index("CanManageIndividual(RulerId,EntityId,WorldTick,Permission,bOutAllowed,OutError)"), command.index("if (!bOutAllowed) return true;"))
        self.assertIn("bOutAllowed=View.bAvailable", command)
        sovereign = (WORLD / "OGSovereigntyExecution.cpp").read_text()
        command = sovereign.split("::CanCommandManifestation(", 1)[1].split("::ReadKnownSovereignty(", 1)[0]
        self.assertIn('Kind!=TEXT("ruler") && Kind!=TEXT("character_manifestation") && Kind!=TEXT("npc")', command)
        self.assertIn("CanCommandIndividual(ActingRulerId,ManifestationId,WorldTick,Permission,bOutAllowed,OutError)", command)

    def test_ecology_and_inventory_reject_nonindividual_authority(self):
        ecology = (WORLD / "OGEcologySourceState.cpp").read_text()
        writer = ecology.split("::WriteObservedSurvey(", 1)[1]
        self.assertLess(writer.index('OwnerKind!=TEXT("ruler") && OwnerKind!=TEXT("npc") && OwnerKind!=TEXT("character_manifestation")'), writer.index("Store.AppendWorldEvent("))
        inventory = (WORLD / "OGInventoryStorageService.cpp").read_text()
        custody = inventory.split("bool ReadOwnedItem(", 1)[1].split("bool IsEquipped(", 1)[0]
        self.assertLess(custody.index('Kind!=TEXT("ruler") && Kind!=TEXT("npc") && Kind!=TEXT("character_manifestation")'), custody.index("if (Item.OwnerEntityId==Ruler) return true;"))


if __name__ == "__main__":
    unittest.main()
