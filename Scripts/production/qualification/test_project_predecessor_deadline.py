"""Portable wiring guard for persisted Project predecessor authority."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGProjectService.cpp"


class ProjectPredecessorDeadlineTests(unittest.TestCase):
    def test_completed_predecessor_must_be_local_earlier_and_due(self):
        text = SOURCE.read_text(encoding="utf-8")
        settlement = text.split("bool SettleConditionalPhase(", 1)[1]
        before_outputs = settlement.split("Plan.Produces", 1)[0]
        for field in ("PhaseIndices.Find(Prerequisite)", 'Earlier->Status != TEXT("completed")',
                      "Earlier->ProjectId != Project.ProjectId", "Earlier->Sequence >= Phase.Sequence",
                      "Earlier->ResolveWorldTick > Phase.ResolveWorldTick"):
            self.assertIn(field, before_outputs)
        self.assertRegex(text, r"SettleConditionalPhase\(Store, Project, Phase, Plan, OutPhases, PhaseIndices,\s+ReceiptId, OutError\)")


if __name__ == "__main__":
    unittest.main()
