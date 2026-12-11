"""The legacy deadline toggle cannot stand in for regained effective World control."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class DirectReclaimDiagnosticOnlyTests(unittest.TestCase):
    def test_generic_ingress_refuses_reclaim_and_exposes_only_diagnostic_menu(self):
        cpp = (SRC / "Private/Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        execute = cpp.split("Result.bChanged = true;", 1)[1]
        branch = execute.split("case EOGFoundationStrategicAction::ReclaimClaim:", 1)[1].split(
            "case EOGFoundationStrategicAction::ActivateCore:", 1)[0]
        self.assertLess(branch.index("Action == EOGFoundationStrategicAction::ReclaimClaim && !Context.bDiagnostic"),
                        branch.index("Service.ReclaimTerritory("))
        menu = cpp.split("::GetMenuEntries(", 1)[1].split("return Entries;", 1)[0]
        generic, diagnostic = menu.split("if (C.bDiagnostic)", 1)
        self.assertNotIn("EOGFoundationStrategicAction::ReclaimClaim", generic)
        self.assertIn("EOGFoundationStrategicAction::ReclaimClaim", diagnostic)
        self.assertIn("Context.bDiagnostic && Context.OwnerId != DiagnosticOwner()", cpp)

    def test_deadline_toggle_cannot_be_called_as_public_world_authority(self):
        header = (SRC / "Public/World/OGTerritoryControlService.h").read_text()
        public, private = header.split("private:", 1)
        self.assertNotIn("ReclaimTerritory(", public)
        self.assertIn("ReclaimTerritory(", private)
        self.assertIn("friend class FOGVerticalSliceScenarioHarness;", private)
        self.assertIn("friend class FOGTerritoryReclamationAndSovereigntyTest;", private)


if __name__ == "__main__":
    unittest.main()
