"""Portable contract: a parent Project cannot settle ahead of its authored work."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class ProjectParentPhaseDependency(unittest.TestCase):
    def test_completed_parent_requires_resolved_subwork(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGProjectService.cpp").read_text(
            encoding="utf-8"
        )
        refresh = src.split("bool FOGProjectService::RefreshProject(", 1)[1]
        refresh = refresh.split("bool FOGProjectService::SetProjectPhase(", 1)[0]
        self.assertIn("ProjectPhaseFinishedBy(Phase, ProjectId, CurrentWorldTick)", refresh)
        self.assertIn("if (bFinishedWork)", refresh)
        self.assertLess(refresh.index("if (bFinishedWork)"),
                        refresh.index("Project.Status = EOGProjectStatus::Completed"))

    def test_shared_admission_enforces_the_existing_authored_project_window(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGProjectService.cpp").read_text(
            encoding="utf-8"
        )
        setter = src.split("bool FOGProjectService::SetProjectPhase(", 1)[1]
        setter = setter.split("bool FOGProjectService::ListOwnedProjects(", 1)[0]
        for marker in ("Phase.StartWorldTick < Project.StartWorldTick",
                       "Phase.ResolveWorldTick < Phase.StartWorldTick",
                       "Phase.ResolveWorldTick > Project.ResolveWorldTick"):
            self.assertLess(setter.index(marker), setter.index("FOGProjectPhasePlan Incoming"))
