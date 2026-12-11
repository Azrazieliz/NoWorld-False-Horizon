"""Static source contracts for Domain Core fusion authority (no engine execution)."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class DomainCoreSynthesisIngressTests(unittest.TestCase):
    def test_strategic_command_does_not_author_a_production_outcome(self):
        cpp = (SOURCE / "Private/Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        branch = cpp.split("case EOGFoundationStrategicAction::FuseCores:", 1)[1].split(
            "case EOGFoundationStrategicAction::RefreshHeart:", 1)[0]
        self.assertLess(branch.index("if (!Context.bDiagnostic)"), branch.index("Store.TryReadDomainCore("))
        self.assertLess(branch.index("if (!Context.bDiagnostic)"), branch.index(".FuseCores(C.Fusion,"))
        self.assertIn("Context.bDiagnostic && Context.OwnerId != DiagnosticOwner()", cpp)

    def test_fixture_plan_is_not_a_public_store_mutation(self):
        header = (SOURCE / "Public/World/OGDomainCoreService.h").read_text()
        public, private = header.split("private:", 1)
        self.assertNotIn("FuseCores(", public)
        self.assertIn("FuseCores(", private)
        self.assertIn("friend class FOGFoundationStrategicRuntime;", private)
        self.assertIn("friend class FOGDomainCoreFusionLineageTest;", private)
        self.assertIn("friend class FOGDomainCoreWideFusionOrdinalTest;", private)


if __name__ == "__main__":
    unittest.main()
