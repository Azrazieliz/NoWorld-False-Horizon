"""Portable wiring contract for the authoritative Dispatch delay deadline."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class DispatchDelaySameDeadline(unittest.TestCase):
    def test_existing_delay_does_not_authorize_resolution_at_a_conflicting_tick(self):
        cpp = (ROOT / "World/OGDispatchService.cpp").read_text()
        service = cpp.split("::ResolveDispatchWithAuthority(", 1)[1]
        admission = service.index("OutDispatch.DelayUntilWorldTick != OutDispatch.ResolveWorldTick")
        self.assertLess(admission, service.index("if (CurrentWorldTick <"))
        self.assertLess(admission, service.index("if (!Resolver("))
        self.assertIn("OutDispatch.DelayUntilWorldTick =\n            Resolution.DelayUntilWorldTick", service)
        self.assertIn("OutDispatch.ResolveWorldTick =\n            Resolution.DelayUntilWorldTick", service)

    def test_writer_and_reader_require_exact_delay_authority(self):
        cpp = (ROOT / "Persistence/OGSQLiteWorldStore.Strategy.cpp").read_text()
        writer, reader = cpp.split("::UpsertDispatch(", 1)[1].split("::TryReadDispatch(", 1)
        self.assertIn("Dispatch.DelayUntilWorldTick != Dispatch.ResolveWorldTick", writer)
        self.assertIn("Dispatch.Status != EOGDispatchStatus::Active", writer)
        self.assertLess(reader.index("OGSQLiteExactInteger::InRange(Statement, 10, 0, MAX_int64)"),
                        reader.index("OutDispatch.DelayUntilWorldTick ="))


if __name__ == "__main__":
    unittest.main()
