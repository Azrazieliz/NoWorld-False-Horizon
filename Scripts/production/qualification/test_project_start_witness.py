"""Portable wiring guard for owned Project and facility-order discovery."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGProjectService.cpp"


class ProjectStartWitnessTests(unittest.TestCase):
    def test_project_start_event_must_identify_the_exact_canonical_order(self):
        text = SOURCE.read_text(encoding="utf-8")
        owned = text.split("bool FOGProjectService::ListOwnedProjects(", 1)[1].split(
            "bool FOGProjectService::IsActiveAssignment(", 1)[0]
        for field in ("Event.EventType != ProjectStarted", "Event.RelatedEntities.Num() != 1",
                      "Event.WorldTick != Project.StartWorldTick",
                      'TEXT("subject_id"), Subject', 'TEXT("action"), Action',
                      "Subject != Id.ToString()", "Action != ProjectStarted.ToString()",
                      'TEXT("outcome"), Outcome'):
            self.assertLess(owned.index(field), owned.index("Seen.Add(Id)"))
        self.assertIn("Event owner Project history", owned)


if __name__ == "__main__":
    unittest.main()
