"""Portable contract: a completed facility order cannot hide unfinished subwork."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class LocalFacilityFinishedPhases(unittest.TestCase):
    def test_exact_local_order_also_proves_its_phases_at_the_cutoff(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGProjectService.cpp").read_text(
            encoding="utf-8"
        )
        guard = src.split("if (Unmet.IsEmpty() && !Plan.RequiredFacilityOrders.IsEmpty())", 1)[1]
        guard = guard.split("if (Unmet.IsEmpty() && !Plan.RequiredAssignmentRoles.IsEmpty())", 1)[0]
        self.assertIn("Store.ListProjectPhases(Order.ProjectId, FacilityPhases, Error)", guard)
        self.assertIn("ProjectPhaseFinishedBy(Work, Order.ProjectId, Phase.ResolveWorldTick)", guard)
        predicate = src.split("bool ProjectPhaseFinishedBy(", 1)[1].split("bool SettleConditionalPhase(", 1)[0]
        for marker in ('Work.ProjectId != ProjectId', 'Work.ResolveWorldTick > Cutoff',
                       'Work.Status == TEXT("completed") && Work.ProgressBps == 10000',
                       'Work.Status != TEXT("skipped")', 'WorkPlan.bOptional'):
            self.assertIn(marker, predicate)
        self.assertIn("if (!bProven)", guard)
