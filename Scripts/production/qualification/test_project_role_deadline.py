"""Portable inspection guard for general Project assignment deadline enforcement."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/World/OGProjectService.cpp")


class ProjectRoleDeadlineTests(unittest.TestCase):
    def test_general_phase_roles_use_causal_dates_before_accepting_a_role(self):
        source = SOURCE.read_text(encoding="utf-8")
        settle = source.split("bool SettleConditionalPhase(", 1)[1]
        roles = settle.split("if (Unmet.IsEmpty() && !Plan.RequiredAssignmentRoles.IsEmpty())", 1)[1]
        roles = roles.split("FOGEcologySourceState Destination", 1)[0]
        self.assertIn("ReadAssignmentChangeTick(*State, bHasAssignmentTick, AssignmentTick)", roles)
        self.assertIn("AssignmentTick < Project.StartWorldTick || AssignmentTick >= Phase.ResolveWorldTick", roles)
        self.assertLess(roles.index("Assigned.AcquisitionWorldTick <= (bHasAssignmentTick ? AssignmentTick : Phase.ResolveWorldTick)"),
                        roles.index("FilledRoles.Add(Assignment.RoleId)"))
        self.assertIn("Assigned.AcquisitionWorldTick >= 0", roles)


if __name__ == "__main__":
    unittest.main()
