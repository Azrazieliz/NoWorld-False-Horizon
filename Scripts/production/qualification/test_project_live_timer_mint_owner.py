"""Portable exact ownership checks for production Project timer minting."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class ProjectLiveTimerMintOwnerTests(unittest.TestCase):
    def test_only_installed_order_may_mint_production_deadline(self):
        cpp = (SRC / "Private/Runtime/OGFoundationStrategicRuntime.cpp").read_text()
        api, mint = cpp.split("bool FOGFoundationStrategicRuntime::ScheduleDueActionInternal(", 1)
        self.assertIn("ScheduleDueActionInternal(Context, Subject, Kind, Tick, DueTick, OutSchedule, Error, false)", api)
        self.assertLess(mint.index("if (Issued.ScheduleId.IsValid())"),
                        mint.index("!Context.bDiagnostic && !bOwnsProjectIssuance"))
        self.assertLess(mint.index("!Context.bDiagnostic && !bOwnsProjectIssuance"),
                        mint.index("C.Action = EOGFoundationStrategicAction::ScheduleContent"))
        self.assertIn("Project.StartWorldTick != Tick", mint)

    def test_live_issuer_publishes_all_timers_with_same_clock_and_date(self):
        cpp = (SRC / "Private/World/OGTerritoryProjectDefinition.cpp").read_text()
        issuer = cpp.split("bool UOGTerritoryProjectDefinition::Issue(", 1)[1]
        issue = issuer.index("Runtime.ExecuteInternal(")
        for marker in ("!Clock", "&Clock->Store != &Store", "Clock->GetGameplayObservationTick() != WorldTick",
                       "Store.IsWriteTransactionActive()"):
            self.assertLess(issuer.index(marker), issue)
        self.assertEqual(issuer.count("Runtime.ScheduleDueActionInternal("), 2)
        self.assertIn("Clock->CommitTransactionWithDueActions(", issuer)
        self.assertIn("Clock->CommitNestedTransactionWithDueActions(", issuer)
        self.assertIn("bNestedExecution && !Clock->IsResolvingGameplayAction()", issuer)
        self.assertNotIn("Clock && !PhaseSchedules", issuer)


if __name__ == "__main__":
    unittest.main()
