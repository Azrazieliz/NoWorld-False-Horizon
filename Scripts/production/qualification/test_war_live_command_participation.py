"""Portable exact ingress checks for the actual live War authority."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class WarLiveCommandParticipationTests(unittest.TestCase):
    def test_scoped_live_command_requires_exact_open_participant_interval(self):
        cpp = (SRC / "Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        authority = cpp.split("bool CheckWar(", 1)[1].split("bool CheckDispatchParticipants(", 1)[0]
        self.assertIn("Store.ListWarParticipantHistory(War.WarId", authority)
        for marker in ("WorldTick < War.StartWorldTick", "Membership.FactionId != Context.FactionId",
                       "Membership.SideIndex != Participant->SideIndex",
                       "Membership.JoinedWorldTick < War.StartWorldTick",
                       "Membership.JoinedWorldTick > WorldTick", "Membership.bHasLeftWorldTick",
                       "OpenMemberships != 1"):
            self.assertIn(marker, authority)
        execute = cpp.split("Result.bChanged = true;", 1)[1].split("default: return Fail", 1)[0]
        self.assertEqual(execute.count("CheckWar(Store, Context, C.WorldTick, Error)"), 4)

    def test_persistent_participant_reads_do_not_coerce_noninteger_ticks(self):
        cpp = (SRC / "Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp").read_text()
        read = cpp.split("::ListWarParticipantHistory(", 1)[1].split("FOGWarParticipantHistoryRecord History;", 1)[0]
        for exact in ("InRange(Statement, 1, 0, MAX_int32)", "InRange(Statement, 2, 0, MAX_int64)",
                      "InRange(Statement, 3, Joined, MAX_int64)", "OutHistory.Reset()"):
            self.assertIn(exact, read)


if __name__ == "__main__":
    unittest.main()
