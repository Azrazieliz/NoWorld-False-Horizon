"""Portable contract: a held cast cannot acquire a different same-ID ability."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class NativeWorldHeldDefinition(unittest.TestCase):
    def test_exact_key_captured_and_recovered(self):
        world = (SOURCE / "OGWorldAbilityRuntime.cpp").read_text()
        self.assertIn("Cast.AcceptedAbilityKey=NativeAbilityStorageKey(*Ability)", world)
        codec = (SOURCE / "OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("F.Field(V.AcceptedAbilityKey)", codec)
        self.assertIn("AcceptedAbilityKey!=C.AcceptedAbilityKey", codec)
        self.assertIn("B.FindAcceptedWorldCastAbility(C,*Owner)", codec)

    def test_impact_and_finish_refuse_a_different_definition_but_refund_uses_original(self):
        world = (SOURCE / "OGWorldAbilityRuntime.cpp").read_text()
        step = world.split("bool FOGTurnBattle::ApplyWorldAbilityStep", 1)[1].split(
            "bool FOGTurnBattle::CompleteWorldOwnerAction", 1)[0]
        self.assertGreaterEqual(step.count("Candidate.HasCurrentWorldCastAbility(Cast,*Source,Error)"), 3)
        finish = world.split("bool FOGTurnBattle::FinishWorldAbility", 1)[1].split(
            "bool FOGTurnBattle::CancelWorldAbilityMutating", 1)[0]
        self.assertIn("HasCurrentWorldCastAbility(*Found,*CurrentSource,Error)", finish)
        cancel = world.split("bool FOGTurnBattle::CancelWorldAbilityMutating", 1)[1]
        self.assertIn("FindAcceptedWorldCastAbility(Cast,*Owner)", cancel)
        self.assertIn("Accepted->RequiredSourceCapabilities", finish)
        self.assertIn("Candidate.QueryNativeCapabilities(*Owner,Accepted->RequiredSourceCapabilities,Allowed,Error)", world)


if __name__ == "__main__":
    unittest.main()
