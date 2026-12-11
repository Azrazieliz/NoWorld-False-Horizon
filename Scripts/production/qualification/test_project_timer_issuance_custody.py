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


if __name__ == "__main__":
    unittest.main()
