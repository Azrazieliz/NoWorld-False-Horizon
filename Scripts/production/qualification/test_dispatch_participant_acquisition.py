"""Portable source contract for as-of acquired participants in live Dispatch."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SRC = (ROOT / "Source/OfflineGame/Private/World/OGGatheringDispatch.cpp").read_text()


class DispatchAcquisitionTests(unittest.TestCase):
    def test_participant_ownership_requires_valid_acquisition_as_of_action(self):
        eligibility = SRC.split("bool IsActiveOwned(", 1)[1].split("bool SettleEcologyExtraction", 1)[0]
        self.assertIn("int64 Tick", eligibility)
        self.assertIn("FOGSovereigntyService(Store).CanCommandManifestation(Ruler,Participant,Tick,NAME_None,Commandable,Error)", eligibility)
        self.assertIn("if (!Commandable) return true;", eligibility)
        authority = (ROOT / "Source/OfflineGame/Private/World/OGCharacterWorldLifeExecution.cpp").read_text()
        self.assertIn("Copy.ManifestationId!=EntityId", authority)
        self.assertIn("Copy.IsLiveLifecycle() && Copy.AcquisitionWorldTick>=0 && Copy.AcquisitionWorldTick<=WorldTick", authority)

    def test_retained_ownership_cannot_replace_the_actual_typed_participant(self):
        eligibility = SRC.split("bool IsActiveOwned(", 1)[1].split("bool SettleEcologyExtraction", 1)[0]
        self.assertIn("Owned=false;", eligibility)
        self.assertIn("Store.TryReadEntity(Participant,Found,Kind,State,Revision,Error)", eligibility)
        self.assertIn('Owned=Found && (Kind==TEXT("character_manifestation") || Kind==TEXT("npc"));', eligibility)
        self.assertLess(eligibility.index("if (!Commandable) return true;"),
                        eligibility.index("Store.TryReadEntity("))
        self.assertNotIn("LocalRuler", eligibility)

    def test_all_live_participant_checks_use_their_operation_tick(self):
        callers = [line.strip() for line in SRC.splitlines() if "!IsActiveOwned(" in line]
        self.assertEqual(callers, [
            "(bAccess && !IsActiveOwned(Store, Order.OwnerEntityId, Participant, Tick, bOwned, Error)))",
            "if (!IsActiveOwned(Store,Ruler,Participant,Tick,Owned,Error)) return false;",
            "if (!IsActiveOwned(Store, Ruler, Participant, Tick, Owned, Error)) return false;",
            "if (!IsActiveOwned(Store,Order.OwnerEntityId,Participant,Tick,Owned,Failure)) return false;",
            "(Access && !IsActiveOwned(Store,Order.OwnerEntityId,Order.ParticipantEntityIds[0],Tick,Owned,Failure))) return false;",
        ])


if __name__ == "__main__":
    unittest.main()
