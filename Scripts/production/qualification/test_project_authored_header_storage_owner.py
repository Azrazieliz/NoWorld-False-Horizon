"""Portable production custody for installed Project headers and source envelopes."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class ProjectAuthoredHeaderStorageOwnerTests(unittest.TestCase):
    def test_generic_writer_cannot_cancel_or_replace_a_modern_project_header(self):
        cpp = (SRC / "Private/Persistence/OGSQLiteWorldStore.Territory.cpp").read_text()
        writer = cpp.split("bool FOGSQLiteWorldStore::UpsertProject(", 1)[1].split(
            "bool FOGSQLiteWorldStore::TryReadProject(", 1)[0]
        self.assertLess(writer.index("BeginTransaction(OutError)"), writer.index("TryReadProject(Project.ProjectId"))
        self.assertLess(writer.index("RequiresOwnedProjectExecution(Prior"),
                        writer.index("Project.Status"))
        gate = writer.index("if (!Authority")
        mutation = writer.index("if (!UpsertEntity(")
        self.assertLess(gate, mutation)
        for field in ("OwnerEntityId", "LocationId", "ProjectTypeId", "StartWorldTick",
                      "ResolveWorldTick", "PayloadJson"):
            self.assertLess(writer.index(f"Project.{field} != Prior.{field}"), mutation)

    def test_only_real_project_execution_supplies_header_write_authority(self):
        cpp = (SRC / "Private/World/OGProjectService.cpp").read_text()
        executing = cpp.split("bool FOGProjectService::RefreshProjectInternal(", 1)[1].split(
            "bool FOGProjectService::SetProjectPhase(", 1)[0]
        self.assertIn("bOwnsExecution ? &Authority : nullptr", executing)
        header = (SRC / "Public/Persistence/OGWorldStore.h").read_text()
        self.assertIn("class FOGProjectWriteAuthority final", header)
        self.assertIn("friend class FOGProjectService;", header.split("class FOGProjectWriteAuthority final", 1)[1])


if __name__ == "__main__":
    unittest.main()
