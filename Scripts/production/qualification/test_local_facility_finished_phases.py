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
        for marker in ('Work.ProjectId == Order.ProjectId', 'Work.ResolveWorldTick <= Phase.ResolveWorldTick',
                       'Work.Status == TEXT("completed") && Work.ProgressBps == 10000',
                       'Work.Status != TEXT("skipped")'):
            self.assertIn(marker, guard)
        self.assertIn("if (!bProven)", guard)
