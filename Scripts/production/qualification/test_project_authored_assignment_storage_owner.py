"""Portable owner and transaction contract for actual Project assignments."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class ProjectAuthoredAssignmentStorageOwnerTests(unittest.TestCase):
    def test_generic_writer_cannot_publish_or_backdate_an_installed_roles_row(self):
        cpp = (SRC / "Private/Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp").read_text()
        writer = cpp.split("bool FOGSQLiteWorldStore::UpsertProjectAssignment(", 1)[1].split(
            "bool FOGSQLiteWorldStore::ListProjectAssignments(", 1)[0]
        self.assertLess(writer.index("BeginTransaction(OutError)"), writer.index("RequiresOwnedProjectExecution(Parent"))
        self.assertLess(writer.index("RequiresOwnedProjectExecution(Parent"), writer.index("if (bRequiresOwner && !Authority)"))
        self.assertLess(writer.index("if (bRequiresOwner && !Authority)"), writer.index("sqlite3_prepare_v2("))
        self.assertLess(writer.index("sqlite3_step"), writer.index("CommitTransaction(OutError)"))

    def test_owned_runtime_reaches_writer_only_after_site_party_and_authored_role_checks(self):
        cpp = (SRC / "Private/World/OGProjectService.cpp").read_text()
        owned, legacy = cpp.split("bool FOGProjectService::SetOwnedPhaseAssignment(", 1)[1].split(
            "bool FOGProjectService::AssignProjectRole(", 1)
        effect = owned.index("Store.UpsertProjectAssignment(Assignment, Error, &Authority)")
        for proof in ("bRequiresOwner && !ExpectedIssuedLocation.IsValid()", "HasSecuredControlAtLocation(", "Copy.AcquisitionWorldTick > Tick",
                      "if (!bRoleOpen)", "ReadAssignmentChangeTick("):
            self.assertLess(owned.index(proof), effect)
        self.assertIn("Store.UpsertProjectAssignment(\n        Assignment,\n        OutError)", legacy)


if __name__ == "__main__":
    unittest.main()
