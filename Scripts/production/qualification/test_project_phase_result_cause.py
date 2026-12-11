"""Portable source contract for attributing actual phase receipts to strategic outcomes."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ProjectPhaseResultCauseTests(unittest.TestCase):
    def test_phase_event_ids_are_returned_only_after_shared_project_commit(self):
        src = (ROOT / "World/OGProjectService.cpp").read_text()
        self.assertIn("OutReceiptId = Event.EventId", src)
        self.assertIn("StagedPhaseReceipts.Add(ReceiptId)", src)
        refresh = src.split("bool FOGProjectService::RefreshProject(", 1)[1].split(
            "bool FOGProjectService::SetProjectPhase(", 1)[0]
        self.assertIn("RefreshProjectPhases(ProjectId, CurrentWorldTick, Phases, OutError, &PhaseReceipts)", refresh)
        self.assertLess(refresh.index("if (!Store.CommitTransaction("),
                        refresh.index("*OutPhaseReceipts = MoveTemp(PhaseReceipts)"))

    def test_phase_only_settlement_is_not_crud_replay(self):
        runtime = (ROOT / "Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        refresh = runtime.split("case EOGFoundationStrategicAction::RefreshProject:", 1)[1].split("case ", 1)[0]
        self.assertIn("|| !PhaseReceipts.IsEmpty()", refresh)
        self.assertIn('TEXT("phase_consequence_event_ids")', refresh)
        resolver = runtime.split("bool FOGFoundationStrategicRuntime::ResolveDueAction(", 1)[1]
        self.assertIn('SetObjectField(TEXT("strategic_result"), ResultOutcome)', resolver)
        self.assertIn('SetStringField(TEXT("strategic_event_id"), Result.EventId.ToString())', resolver)


if __name__ == "__main__":
    unittest.main()
