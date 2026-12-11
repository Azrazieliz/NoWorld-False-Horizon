"""Portable wiring guard for exact authored Project site and definition identity."""
from pathlib import Path
import unittest

PRIVATE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ProjectSiteAndTypeWitnessTests(unittest.TestCase):
    def test_strategic_writer_records_exact_inputs_used_by_facility_order_discovery(self):
        writer = (PRIVATE / "Runtime/OGFoundationStrategicRuntime.cpp").read_text(encoding="utf-8")
        self.assertIn('EventPayload->SetStringField(TEXT("project_type_id"), C.DefinitionId.ToString())',writer)
        self.assertIn('EventPayload->SetStringField(TEXT("project_location_id"), Context.LocationId.ToString())',writer)
        project = (PRIVATE / "World/OGProjectService.cpp").read_text(encoding="utf-8")
        owned = project.split("bool FOGProjectService::ListOwnedProjects(",1)[1]
        for marker in ('Receipt->HasField(TEXT("project_type_id"))',
                       'Receipt->HasField(TEXT("project_location_id"))',
                       "ReceiptType != Project.ProjectTypeId.ToString()", "ReceiptLocation != Project.LocationId.ToString()"):
            self.assertLess(owned.index(marker),owned.index("Out.Add(MoveTemp(Project))"))
        self.assertIn("Order.Status == EOGProjectStatus::Completed && Order.ProgressBps == 10000",project)


if __name__ == "__main__":
    unittest.main()
