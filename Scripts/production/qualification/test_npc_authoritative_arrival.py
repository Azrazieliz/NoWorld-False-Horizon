"""Portable source contract for specializing Director completion to actual NPC arrival."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"
SRC = (ROOT / "OGFoundationWorldSimulationRuntime.cpp").read_text()


class CanonicalNPCArrivalTests(unittest.TestCase):
    def test_completed_projection_joins_exact_direct_physical_arrival(self):
        branch = SRC.split('else if (State.Schedule.Status == TEXT("completed"))', 1)[1].split(
            "bool FOGFoundationWorldSimulationRuntime::ActivateDue", 1)[0]
        self.assertIn("ReadCanonicalCompletion(State.Schedule, Tick, Completion, Error)", branch)
        self.assertIn("ListWorldEvents(State.Schedule.ScheduleId, ArrivalEventType(), false, 2", branch)
        self.assertIn("Arrivals[0].PrimaryEntity != Entity", branch)
        self.assertIn("Arrivals[0].WorldTick != Completion.WorldTick", branch)
        self.assertIn("Arrivals[0].RelatedEntities.Contains(State.Schedule.ScheduleId)", branch)
        self.assertIn("ArrivalPosition != CompletionPosition", branch)
        self.assertIn("State.Destination.LocationId", branch)

    def test_both_receipts_already_share_writer_and_root_commit(self):
        checkpoint = SRC.split("bool FOGFoundationWorldSimulationRuntime::Checkpoint(", 1)[1].split(
            "bool FOGFoundationWorldSimulationRuntime::CheckpointControlled(", 1)[0]
        self.assertLess(checkpoint.index("CompleteSchedule(Current.Schedule.ScheduleId, Tick, Text, Error)"),
                        checkpoint.index("Store.AppendWorldEvent(Event, Error)"))
        self.assertIn("Event.PayloadJson = Text", checkpoint)


if __name__ == "__main__":
    unittest.main()
