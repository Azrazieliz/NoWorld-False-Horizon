"""Portable contract: historical facility completion is not current site control."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class LocalFacilityEffectiveControl(unittest.TestCase):
    def test_requirements_use_existing_secured_control_at_exact_phase_deadline(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGProjectService.cpp").read_text(
            encoding="utf-8"
        )
        guard = src.split("if (Unmet.IsEmpty() && !Plan.RequiredFacilityOrders.IsEmpty())", 1)[1]
        guard = guard.split("if (Unmet.IsEmpty() && !Plan.RequiredAssignmentRoles.IsEmpty())", 1)[0]
        self.assertIn("HasSecuredControlAtLocation(", guard)
        self.assertIn("Project.LocationId, Project.OwnerEntityId, FOGEntityId(), Phase.ResolveWorldTick,", guard)
        self.assertLess(guard.index("if (!bSecured)"), guard.index("ListOwnedProjects"))
        self.assertIn("if (!Unmet.IsEmpty()) break;", guard)
