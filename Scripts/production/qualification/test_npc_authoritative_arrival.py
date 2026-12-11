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
        director = (ROOT.parent / "World/OGWorldDirectorService.cpp").read_text()
        self.assertIn("VerifyNativeNavigationArrival(Schedule, Completion[0].WorldTick", director)
        self.assertIn("Arrivals[0].PrimaryEntity!=Subject", director)
        self.assertIn("Arrivals[0].WorldTick!=Tick", director)
        self.assertIn("Arrivals[0].RelatedEntities.Contains(Schedule.ScheduleId)", director)
        self.assertIn("Arrived!=Completed", director)
        self.assertIn("LocationId==Location", director)

    def test_both_receipts_already_share_writer_and_root_commit(self):
        checkpoint = SRC.split("bool FOGFoundationWorldSimulationRuntime::Checkpoint(", 1)[1].split(
            "bool FOGFoundationWorldSimulationRuntime::CheckpointControlled(", 1)[0]
        arrival = checkpoint.index("Store.AppendWorldEvent(Event, Error)")
        completion = checkpoint.index("CompleteScheduleWithAuthority(")
        self.assertLess(arrival, completion)
        self.assertLess(completion, checkpoint.rindex("Transaction.Commit(Error)"))
        self.assertIn("Event.PayloadJson = Text", checkpoint)


if __name__ == "__main__":
    unittest.main()
