"""Portable source contract for read-only Project menus and canonical settlement."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ProjectClockOwnershipTests(unittest.TestCase):
    def test_ui_never_settles_or_reconstructs_project_deadlines(self):
        projects = (ROOT / "UI/OGGate12NativeRulerProjects.cpp").read_text()
        widget = (ROOT / "UI/OGGate12NativeRulerWidget.cpp").read_text()
        self.assertNotIn("RestoreTerritoryProjectDeadlines(", widget + projects)
        self.assertNotIn("EOGFoundationStrategicAction::RefreshProject", projects)
        self.assertNotIn("ScheduleDueAction(", projects)
        self.assertEqual(projects.count("FOGProjectService::ObservedPendingProgress("), 2)
        service = (ROOT / "World/OGProjectService.cpp").read_text()
        projection = service.split("int32 FOGProjectService::ObservedPendingProgress(", 1)[1].split(
            "bool FOGProjectService::StartProject(", 1)[0]
        self.assertIn("Tick >= Due", projection)
        self.assertIn("ProjectProgressAt(Start, Due, Tick", projection)
        self.assertNotIn("Store.", projection)

    def test_production_settlement_requires_the_preserved_clock_resolver(self):
        runtime = (ROOT / "Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        branch = runtime.split("case EOGFoundationStrategicAction::RefreshProject:", 1)[1].split("case ", 1)[0]
        self.assertIn("!Context.bDiagnostic && !bValidatedStrategicDeadline", branch)
        due = runtime.split("bool FOGFoundationStrategicRuntime::ResolveDueAction(", 1)[1]
        self.assertIn("!Context.bDiagnostic && !Store.IsWriteTransactionActive()", due)
        self.assertIn("ReadCanonicalActivation(Canonical, ObservedTick", due)
        self.assertIn("ExecuteInternal(Context, C, Result, Error, true)", due)


if __name__ == "__main__":
    unittest.main()
