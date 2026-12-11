"""Portable authority contract for native NPC coordinate-frame custody."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGWorldSimulationReceiver.cpp"


class NpcWorldCheckpointFrameTests(unittest.TestCase):
    def test_native_checkpoint_requires_the_exact_rehydrated_frame(self):
        src = SOURCE.read_text(encoding="utf-8")
        save = src.split("::SavePhysicalCheckpoint(", 1)[1].split("::TryReadResidentNpcPresence(", 1)[0]
        self.assertIn("Store->IsWriteTransactionActive()", save)
        self.assertIn("FindLocationFrame(Accepted.Presence.LocationId, Error)", save)
        self.assertIn("LocationFrame.Get() != Frame || !OwnsNpcFrame(Frame)", save)
        self.assertLess(save.index("!OwnsNpcFrame(Frame)"), save.index("Runtime.Checkpoint("))
        self.assertIn("TStrongObjectPtr<UOGWorldSimulationDefinition> Definition", save)
        self.assertLess(save.index("Runtime.Checkpoint("), save.index("Prepared.Get() != Definition.Get()"))
        self.assertLess(save.index("Prepared.Get() != Definition.Get()"), save.index("Runtime.Read(*Definition"))
        projection = src.split("::TryReadResidentNpcPresence(", 1)[1].split("::Refresh(", 1)[0]
        self.assertIn("!OwnsNpcFrame(Frame)", projection)

    def test_refresh_rehydrates_before_accepting_a_replaced_or_changed_frame(self):
        src = SOURCE.read_text(encoding="utf-8")
        proof = src.split("::OwnsNpcFrame(", 1)[1].split("::SavePhysicalCheckpoint(", 1)[0]
        self.assertIn("AcceptedNpcFrame.Get() != Frame", proof)
        self.assertIn("Transform.GetRotation() == AcceptedNpcFrameTransform.GetRotation()", proof)
        refresh = src.split("::Refresh()", 1)[1].split("::TickComponent(", 1)[0]
        self.assertIn("!OwnsNpcFrame(LocationFrame.Get())", refresh)
        self.assertLess(refresh.index("Pawn->SetActorLocation("), refresh.index("AcceptedNpcFrame = LocationFrame;"))
        self.assertLess(refresh.index("AcceptedNpcFrame = LocationFrame;"), refresh.index("AI->MoveTo(Request)"))

    def test_interaction_does_not_read_through_new_streamed_frame_ambiguity(self):
        src = SOURCE.read_text(encoding="utf-8")
        unique = src.split("::ResolveUniqueLocationFrame(", 1)[1].split("::FindLocationFrame(", 1)[0]
        self.assertIn("if (Found) return FailBody", unique)
        projection = src.split("::TryReadResidentNpcPresence(", 1)[1].split("::Refresh(", 1)[0]
        self.assertLess(projection.index("ResolveUniqueLocationFrame(Current.Presence.LocationId"),
                        projection.index("Out = Current.Presence"))
        self.assertIn("if (LiveFrame != Frame)", projection)



if __name__ == "__main__":
    unittest.main()
