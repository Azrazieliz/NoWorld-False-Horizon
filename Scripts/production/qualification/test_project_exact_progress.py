"""Portable exact arithmetic oracle and source contract for Project progress."""
from fractions import Fraction
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGProjectService.cpp"
MAX_I64 = (1 << 63) - 1


class ProjectExactProgressTests(unittest.TestCase):
    def test_project_and_phase_use_the_same_checked_integer_projection(self):
        src = SOURCE.read_text(encoding="utf-8")
        self.assertIn("OGCheckedTimeProjection::TryMulDiv(", src)
        self.assertNotIn("FloorToInt(Elapsed / Duration", src)
        for method, record in (("RefreshProject", "Project"), ("RefreshProjectPhases", "Phase")):
            public = src.split(f"::{method}(", 1)[1].split("\nbool FOGProjectService::", 1)[0]
            self.assertIn(f"{method}Internal(", public)
            body = src.split(f"::{method}Internal(", 1)[1].split("\nbool FOGProjectService::", 1)[0]
            self.assertIn(f"ProjectProgressAt({record}.StartWorldTick, {record}.ResolveWorldTick, CurrentWorldTick,",
                          body)
            self.assertIn(f"{record}.ProgressBps, OutError)) return Rollback();", body)

    def test_i64_elapsed_values_do_not_reach_a_milestone_early(self):
        for start, now, due, exact in (
                (0, MAX_I64 - 1, MAX_I64, 9999),
                (0, (1 << 62) - 2, MAX_I64 - 1, 4999),
                (20, 99, 100, 9875),
                (12, MAX_I64 - 1, MAX_I64, 9999)):
            self.assertEqual(int(10000 * Fraction(now - start, due - start)), exact)
        self.assertEqual(int(float(MAX_I64 - 1) / float(MAX_I64) * 10000.0), 10000)


if __name__ == "__main__":
    unittest.main()
