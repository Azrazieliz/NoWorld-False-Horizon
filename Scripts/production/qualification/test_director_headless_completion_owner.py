"""Portable source contract for terminal ownership of authored headless outcomes."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class DirectorHeadlessCompletionOwnerTests(unittest.TestCase):
    def test_generic_completion_cannot_replace_the_authored_resolver(self):
        cpp = (SRC / "Private/World/OGWorldDirectorService.cpp").read_text()
        header = (SRC / "Public/World/OGWorldDirectorService.h").read_text()
        self.assertIn("return CompleteScheduleWithAuthority(ScheduleId,WorldTick,OutcomeJson,false,OutError);", cpp)
        gate = cpp.split("bool FOGWorldDirectorService::CompleteScheduleWithAuthority(", 1)[1]
        self.assertLess(gate.index("(bPhysicalOwner || !HeadlessResolver.IsNone())"),
                        gate.index("Store.BeginTransaction("))
        self.assertLess(gate.index("Resolver != HeadlessResolver"), gate.index("Store.UpsertWorldDirectorSchedule("))
        self.assertIn("friend class FOGCanonicalClockRuntime;", header.split("private:", 1)[1])

    def test_registered_headless_resolver_owns_completion_in_same_frame(self):
        cpp = (SRC / "Private/Runtime/OGCanonicalClockRuntime.cpp").read_text()
        action = cpp.split("if (!Resolver(Store, Entry.Schedule,", 1)[1]
        self.assertLess(action.index("Stamp.TransactionDepth != 1"),
                        action.index("Director.CompleteScheduleWithAuthority("))
        self.assertIn("Outcome, false, OutError, Entry.Action.ResolverKey", action)
        self.assertLess(action.index("Director.CompleteScheduleWithAuthority("), action.index("Store.CommitTransaction("))


if __name__ == "__main__":
    unittest.main()
