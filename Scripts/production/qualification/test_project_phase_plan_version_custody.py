"""Portable wiring guard for authentic Project plan admission and headless recovery."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class ProjectPhasePlanVersionCustody(unittest.TestCase):
    def test_only_omitted_or_valid_metadata_only_payloads_can_be_timing_only(self):
        plan = (WORLD / "OGProjectPhasePlan.cpp").read_text().split("::ReadFrom(", 1)[1]
        self.assertIn("Payload.TrimStartAndEnd().IsEmpty()",plan)
        self.assertNotIn("!Payload.Contains(PlanField)",plan)
        self.assertLess(plan.index("could not be decoded"),plan.index("if (!Root->HasField(PlanField))"))
        self.assertLess(plan.index('StartsWith(TEXT("conditional_phase_")'),plan.index("if (!Root->HasField(PlanField))"))

    def test_shared_admission_and_clock_consume_exact_same_plan_reader(self):
        service = (WORLD / "OGProjectService.cpp").read_text()
        admission = service.split("::SetProjectPhase(",1)[1].split("::ListOwnedProjects(",1)[0]
        self.assertLess(admission.index("FOGProjectPhasePlan::ReadFrom(Phase.PayloadJson"),
                        admission.index("Store.UpsertProjectPhase("))
        settle = service.split("::RefreshProjectPhases(",1)[1]
        self.assertLess(settle.index("FOGProjectPhasePlan::ReadFrom(Phase.PayloadJson"),
                        settle.index("Phase.Status = TEXT(\"completed\")"))
        self.assertIn("if (Phase.PayloadJson.TrimStartAndEnd().IsEmpty()) State = MakeShared<FJsonObject>()",service)


if __name__ == "__main__":
    unittest.main()
