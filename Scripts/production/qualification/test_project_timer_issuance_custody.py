"""Portable wiring for authoritative scheduling and restoration of real Project orders."""
from pathlib import Path
import unittest

PRIVATE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ProjectTimerIssuanceCustodyTests(unittest.TestCase):
    def test_strategic_effect_is_bound_to_the_same_issued_order_as_facility_discovery(self):
        strategy = (PRIVATE / "Runtime/OGFoundationStrategicRuntime.cpp").read_text(encoding="utf-8")
        issued = strategy.split("bool TryReadOwnedIssuedProject(",1)[1].split(
            "bool CheckOwnedDispatch(",1)[0]
        self.assertIn("ListOwnedProjects(Owner, Record.LocationId, Issued, Error, Id)",issued)
        self.assertIn("bAuthorized = Issued.Num() == 1",issued)
        for anchor in ("::ScheduleDueAction(", "::ResolveDueAction("):
            self.assertIn("CheckOwnedProject(Store,",strategy.split(anchor,1)[1])
        restore = strategy.split("::RestoreProjectDeadlines(",1)[1].split("::ScheduleDueAction(",1)[0]
        self.assertIn("TryReadOwnedIssuedProject(Store, Owner, Subject",restore)
        self.assertIn("if (!bIssued) continue;",restore)
        self.assertLess(restore.index("if (!bIssued) continue;"),restore.index("ByOwner.FindOrAdd(Owner).Add"))
        project = (PRIVATE / "World/OGProjectService.cpp").read_text(encoding="utf-8")
        self.assertIn("OnlyProject.IsValid() ? OnlyProject : Owner",project)
        self.assertIn("if (OnlyProject.IsValid() && Id != OnlyProject) continue;",project)

    def test_schedule_lookup_and_effect_resolve_share_exact_timer_issuance_proof(self):
        strategy = (PRIVATE / "Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        witness = strategy.split("bool IsStrategicTimerIssuance(",1)[1].split("bool FindStrategicTimerIssuance(",1)[0]
        for exact in ("Event.PrimaryEntity != Owner", "Event.RelatedEntities[0] != Schedule.ScheduleId",
                      "Event.WorldTick != Schedule.EligibleSinceWorldTick", "Subject != Schedule.ScheduleId.ToString()",
                      'Payload->TryGetStringField(TEXT("scheduled_due_tick_exact"), Due)'):
            self.assertIn(exact, witness)
        unique = strategy.split("bool FindUniqueStrategicTimer(",1)[1].split("bool CheckProjectPhaseDeadline(",1)[0]
        self.assertIn("if (!bIssued) continue;", unique)
        self.assertIn("Out.ScheduleId.IsValid()", unique)
        source = strategy.split("::ScheduleDueAction(",1)[1].split("::ResolveDueAction(",1)[0]
        self.assertNotIn("Existing[0]", source)
        self.assertIn("Issued.EligibleSinceWorldTick > Tick", source)
        self.assertLess(source.index("FindStrategicTimerIssuance(Store, Issued"),
                        source.rindex("Deadline.Commit(Error)"))
        restore = strategy.split("::RestoreProjectDeadlines(",1)[1].split("::ScheduleDueAction(",1)[0]
        self.assertIn("IsStrategicTimerIssuance(Event, Schedule, Event.PrimaryEntity)",restore)
        self.assertIn("IssuedTimer.ScheduleId != Schedule.ScheduleId",restore)
        resolver = strategy.split("::ResolveDueAction(",1)[1]
        self.assertLess(resolver.index("FindUniqueStrategicTimer(Store, Canonical.ContentId"),
                        resolver.index("ExecuteInternal(Context, C, Result, Error, true)"))
        self.assertIn("IssuedTimer.ScheduleId != Canonical.ScheduleId",resolver)



if __name__ == "__main__":
    unittest.main()
