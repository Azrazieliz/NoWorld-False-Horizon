"""Portable contracts for canonical physical-navigation terminal evidence."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class DirectorPhysicalCompletionOwnershipTests(unittest.TestCase):
    def test_only_the_existing_native_body_writer_can_terminalize_navigation(self):
        header = (SOURCE / "Public/World/OGWorldDirectorService.h").read_text()
        self.assertIn("friend class FOGFoundationWorldSimulationRuntime", header.split("private:", 1)[1])
        writer = (SOURCE / "Private/Runtime/OGFoundationWorldSimulationRuntime.cpp").read_text()
        checkpoint = writer.split("::Checkpoint(", 1)[1].split("::CheckpointControlled(", 1)[0]
        self.assertLess(checkpoint.index("Store.AppendWorldEvent(Event"), checkpoint.index("CompleteScheduleWithAuthority("))
        self.assertLess(checkpoint.index("CompleteScheduleWithAuthority("), checkpoint.rindex("Transaction.Commit("))
        director = (SOURCE / "Private/World/OGWorldDirectorService.cpp").read_text()
        complete = director.split("::CompleteScheduleWithAuthority(", 1)[1]
        self.assertLess(complete.index("bPhysical!=bPhysicalOwner"), complete.index("Store.UpsertWorldDirectorSchedule"))
        self.assertLess(complete.index("VerifyNativeNavigationArrival("), complete.index("Store.UpsertWorldDirectorSchedule"))

    def test_every_terminal_reader_requires_the_same_durable_physical_consequence(self):
        director = (SOURCE / "Private/World/OGWorldDirectorService.cpp").read_text()
        reader = director.split("::ReadCanonicalCompletion(", 1)[1].split("::HasCanonicalFirstReleaseWitness(", 1)[0]
        self.assertIn("VerifyNativeNavigationArrival(Schedule, Completion[0].WorldTick", reader)
        proof = director.split("::VerifyNativeNavigationArrival(", 1)[1].split("::ReadCanonicalCompletion(", 1)[0]
        for marker in ("NativeNavigationArrivalType()", "Arrivals.Num()!=1", "Arrivals[0].PrimaryEntity!=Subject",
                       "Arrivals[0].WorldTick!=Tick", "Arrivals[0].RelatedEntities.Contains(Schedule.ScheduleId)",
                       "Arrived!=Completed"):
            self.assertIn(marker, proof)

    def test_timing_delay_cannot_reassign_physical_resolver_ownership(self):
        source = (SOURCE / "Private/World/OGWorldDirectorService.cpp").read_text()
        delay = source.split("::DelayScheduleWithinAuthoredBound(", 1)[1].split("::ActivateDueContent(", 1)[0]
        self.assertIn("!ProposedResolver.IsNone() && ProposedResolver != PreviousResolver", delay)
        self.assertNotIn("Schedule.DecisionProvenanceJson = DecisionProvenanceJson", delay)
        self.assertNotIn("Schedule.DecisionProvenanceJson =", delay)
        self.assertLess(delay.index("Store.AppendWorldEvent(Event, OutError)"),
                        delay.index("Store.UpsertWorldDirectorSchedule(Schedule, DecisionWorldTick, OutError, Event.EventId)"))
