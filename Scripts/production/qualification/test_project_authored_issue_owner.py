"""Portable wiring guard for genuinely authored Project start receipts."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class ProjectAuthoredIssueOwnerTests(unittest.TestCase):
    def test_generic_start_cannot_issue_production_project_receipt(self):
        cpp = (SRC / "Private/Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        public, internal = cpp.split("bool FOGFoundationStrategicRuntime::ExecuteInternal(", 1)
        self.assertIn("return ExecuteInternal(Context, C, OutResult, Error, false);", public)
        start = internal.split("case EOGFoundationStrategicAction::StartProject:", 1)[1].split(
            "case EOGFoundationStrategicAction::RefreshProject:", 1)[0]
        self.assertLess(start.index("!Context.bDiagnostic && !bValidatedAuthoredProjectStart"),
                        start.index(".StartProject("))
        header = (SRC / "Public/Runtime/OGFoundationStrategicRuntime.h").read_text()
        private = header.split("private:", 1)[1]
        self.assertIn("friend class UOGTerritoryProjectDefinition;", private)
        self.assertIn("bool bValidatedAuthoredProjectStart = false", private)

    def test_only_installed_issuer_in_same_store_can_open_production_path(self):
        authored = (SRC / "Private/World/OGTerritoryProjectDefinition.cpp").read_text()
        call = authored.index("Runtime.ExecuteInternal(Context, Command, Result, Error, false, true)")
        for proof in ("Library->Resolve(DefinitionSystem(), DefinitionId) != this",
                      "&Runtime.Store != &Store", "&Clock->Store != &Store", "Store.BeginTransaction(Error)"):
            self.assertLess(authored.index(proof), call)
        self.assertLess(call, authored.index("Projects.SetProjectPhaseInternal(Phase, Error, true)"))
        self.assertLess(call, authored.index("Clock->CommitTransactionWithDueActions("))


if __name__ == "__main__":
    unittest.main()
