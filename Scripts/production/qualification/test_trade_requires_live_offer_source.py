"""Portable contract: the two native trade entries retain physical offer authority."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class TradeRequiresLiveOfferSource(unittest.TestCase):
    def test_interaction_host_cannot_open_an_unleased_counterparty(self):
        src = (ROOT / "Private/Interaction/OGFoundationInteractionHost.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn("Receiver->ReadActiveWorldOfferLease(P.Character.EntityId, Lease)", src)
        self.assertIn("Screen->OpenWorldObjectActions(Participant->Character.EntityId,Receiver,Error)", src)
        self.assertNotIn("OpenObjectActionsForCounterparty(", src)

    def test_widget_does_not_treat_missing_physical_lease_as_authority(self):
        src = (ROOT / "Private/UI/OGGate12NativeRulerInventory.cpp").read_text(encoding="utf-8")
        self.assertIn("if (!WorldObjectOfferLease.IsValid()) return !ObjectActionCounterpartyId.IsValid();", src)
        self.assertIn("if (!Receiver || Receiver->GetWorld()!=GetWorld() ||", src)
