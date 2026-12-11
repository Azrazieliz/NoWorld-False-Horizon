"""Portable check for exact process ownership on installed Project updates."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class ProjectAuthoredExecutionOwnerTests(unittest.TestCase):
    def test_generic_services_cannot_settle_modern_order_or_individual_phase(self):
        cpp = (SRC / "Private/World/OGProjectService.cpp").read_text()
        header = cpp.split("bool FOGProjectService::RefreshProjectInternal(", 1)[1]
        phases = cpp.split("bool FOGProjectService::RefreshProjectPhasesInternal(", 1)[1]
        for branch, first_effect in ((header, "RefreshProjectPhasesInternal(ProjectId"),
                                     (phases, "SettleConditionalPhase(")):
            self.assertLess(branch.index("!bOwnsExecution &&"), branch.index(first_effect))
            self.assertLess(branch.index("RequiresOwnedProjectExecution("), branch.index(first_effect))
        self.assertIn("RefreshProjectInternal(ProjectId, CurrentWorldTick, OutProject, OutError, OutPhaseReceipts, false)", cpp)
        self.assertIn("RefreshProjectPhasesInternal(ProjectId, CurrentWorldTick, OutPhases, OutError, OutPhaseReceipts, false)", cpp)

    def test_exact_issue_and_registered_due_own_the_only_authorized_paths(self):
        authored = (SRC / "Private/World/OGTerritoryProjectDefinition.cpp").read_text()
        self.assertIn("Projects.RefreshProjectInternal(Result.EntityId, WorldTick, Project, Error, nullptr, true)", authored)
        runtime = (SRC / "Private/Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        action = runtime.split("case EOGFoundationStrategicAction::RefreshProject:\n    {", 1)[1]
        self.assertLess(action.index("!Context.bDiagnostic && !bValidatedStrategicDeadline"),
                        action.index("RefreshProjectInternal(C.SubjectId"))
        self.assertIn("&PhaseReceipts, bValidatedStrategicDeadline", action)


if __name__ == "__main__":
    unittest.main()
