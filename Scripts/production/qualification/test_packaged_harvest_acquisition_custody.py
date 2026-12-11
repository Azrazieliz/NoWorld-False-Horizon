"""Portable contract: packaged physical harvesting owns the participant and payout."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class PackagedHarvestAcquisitionCustody(unittest.TestCase):
    def test_live_resource_payout_requires_participant_already_acquired(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGPackagedEcologySource.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn("Record.ManifestationId==Unit", src)
        self.assertIn("Record.AcquisitionWorldTick>=0 && Record.AcquisitionWorldTick<=Tick", src)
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
