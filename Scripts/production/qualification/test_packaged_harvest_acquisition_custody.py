"""Portable contract: packaged physical harvesting owns the participant and payout."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class PackagedHarvestAcquisitionCustody(unittest.TestCase):
    def test_live_resource_payout_requires_participant_already_acquired(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGPackagedEcologySource.cpp").read_text(
            encoding="utf-8"
        )
        proof = src.split("bool IsOwnedActive(", 1)[1].split("bool SameReceipt(", 1)[0]
        self.assertIn("CanCommandIndividual(Ruler,Unit,Tick,NAME_None,Commandable,Error)", proof)
        self.assertIn("if (Commandable) return true;", proof)
        authority = (ROOT / "Source/OfflineGame/Private/World/OGCharacterWorldLifeExecution.cpp").read_text()
        self.assertIn("Copy.ManifestationId!=EntityId", authority)
        self.assertIn("Copy.IsLiveLifecycle() && Copy.AcquisitionWorldTick>=0 && Copy.AcquisitionWorldTick<=WorldTick", authority)
        self.assertLess(src.index("!IsOwnedActive(Store,Ruler,Unit,Tick,Error)"),
                        src.index("Store.SetResourceBalance(Ruler"))

    def test_replay_needs_actual_participant_and_physical_delivery_links(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGPackagedEcologySource.cpp").read_text(
            encoding="utf-8"
        )
        receipt = src.split("bool SameReceipt(", 1)[1].split("AOGPackagedEcologySource::", 1)[0]
        self.assertIn("Event.RelatedEntities.Contains(Unit)", receipt)
        self.assertIn("Event.RelatedEntities.Contains(FOGEntityId(Id))", receipt)
        self.assertIn('LinkedId(TEXT("item_id")) && LinkedId(TEXT("container_id"))', receipt)
