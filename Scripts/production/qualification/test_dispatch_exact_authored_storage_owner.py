"""Portable authority for active authored Dispatch, immutable mission and party."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class DispatchExactAuthoredStorageOwnerTests(unittest.TestCase):
    def test_raw_writer_cannot_install_strip_or_poison_an_authored_plan(self):
        cpp = (SRC / "Private/Persistence/OGSQLiteWorldStore.Strategy.cpp").read_text()
        writer = cpp.split("bool FOGSQLiteWorldStore::UpsertDispatch(", 1)[1]
        effect = writer.index("if (!UpsertEntity(")
        self.assertLess(writer.index("TryReadDispatch(Dispatch.DispatchId"), effect)
        self.assertLess(writer.index("IsOwnedAuthoredDispatchPolicy(ExistingDispatch.AbortPolicyJson)"), effect)
        self.assertLess(writer.index("IsOwnedAuthoredDispatchPolicy(Dispatch.AbortPolicyJson)"), effect)
        self.assertLess(writer.index("(bExistingAuthored || bIncomingAuthored) && !Authority"), effect)
        self.assertLess(writer.index("Dispatch.ParticipantEntityIds != ExistingDispatch.ParticipantEntityIds"), effect)
        self.assertLess(writer.index("Dispatch.ResolveWorldTick != ExistingDispatch.ResolveWorldTick"), effect)

    def test_scoped_service_only_constructs_authority_and_concrete_mission_writers_are_private(self):
        header = (SRC / "Public/Persistence/OGWorldStore.h").read_text()
        capability = header.split("class FOGDispatchWriteAuthority final", 1)[1]
        self.assertIn("private:\n    friend class FOGDispatchService;", capability)
        concrete = (SRC / "Private/Persistence/OGSQLiteWorldStore.h").read_text()
        public, private = concrete.split("private:", 1)
        for writer in ("UpsertDispatchObjective(", "UpsertDispatchConstraint("):
            self.assertNotIn(writer, public)
            self.assertIn(writer, private)
        dispatch = (SRC / "Private/World/OGDispatchService.cpp").read_text()
        self.assertEqual(dispatch.count("bAuthoredOwner ? &Authority : nullptr"), 2)


if __name__ == "__main__":
    unittest.main()
