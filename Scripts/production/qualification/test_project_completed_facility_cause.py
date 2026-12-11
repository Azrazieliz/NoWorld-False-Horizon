"""Portable checks of the actual authored facility completion evidence chain."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ProjectCompletedFacilityCause(unittest.TestCase):
    def test_strategic_writer_emits_witness_only_for_actual_deadline_transition(self):
        strategy = (SRC / "Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        start = strategy.split('EventPayload->SetStringField(TEXT("project_type_id")', 1)[1]
        self.assertIn('if (!Context.bDiagnostic)\n                EventPayload->SetStringField(TEXT("project_due_tick_exact")',start)
        transition = strategy.split("case EOGFoundationStrategicAction::RefreshProject:\n    {",1)[1]
        transition = transition.split("case EOGFoundationStrategicAction::StartDispatch:",1)[0]
        self.assertIn("Before.Status == EOGProjectStatus::Active && After.Status == EOGProjectStatus::Completed",transition)
        self.assertIn("C.WorldTick == After.ResolveWorldTick",transition)
        self.assertIn('TEXT("project_completed_at_due_tick_exact")',transition)

    def test_only_issued_modern_facilities_require_matching_completion_and_legacy_is_not_rewritten(self):
        world = (SRC / "World/OGProjectService.cpp").read_text()
        receipts = world.split("bool HasProjectCompletionReceipt(",1)[1].split("bool VerifyProjectPhaseReceipt(",1)[0]
        for exact in ("Event.PrimaryEntity != Project.OwnerEntityId", "Event.WorldTick != Project.ResolveWorldTick",
                      "Event.RelatedEntities[0] != Project.ProjectId", "Progress == 10000.0",
                      "Due == LexToString(Project.ResolveWorldTick)"):
            self.assertIn(exact,receipts)
        issuance = world.split("::ListOwnedProjects(",1)[1].split("::IsActiveAssignment(",1)[0]
        self.assertIn('Receipt->HasField(TEXT("project_due_tick_exact"))',issuance)
        self.assertIn("IssuedDue != LexToString(Project.ResolveWorldTick)",issuance)
        facility = world.split("!Plan.RequiredFacilityOrders.IsEmpty()",1)[1]
        self.assertLess(facility.index("VerifyProjectPhaseReceipt(Store, Order, Work, Error)"),
                        facility.index("RequiresCompletionEvidence.Contains(Order.ProjectId)"))
        self.assertIn("Order.StartWorldTick != Order.ResolveWorldTick",facility)
        self.assertIn("if (!bProven && bMissingCompletionEvidence)",facility)


if __name__ == "__main__":
    unittest.main()
