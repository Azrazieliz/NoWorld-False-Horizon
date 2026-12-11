"""Portable Rank pair interval check; not native Unreal execution."""
import itertools
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]


class RankBandPairScope(unittest.TestCase):
    def test_native_authoring_and_admission_use_pair_scope(self):
        cpp = (ROOT / "Source/OfflineGame/Private/Combat/OGNativeEncounterDefinition.cpp").read_text()
        header = (ROOT / "Source/OfflineGame/Public/Combat/OGNativeEncounterDefinition.h").read_text()
        for endpoint in ("Source", "Target"):
            field = f"{endpoint}RankId"
            self.assertIn(f"BlueprintReadOnly) FOGContentId {field};", header)
            self.assertIn(f"!Seen.Contains(B.{field})", cpp)
            self.assertIn(f"B.{field}.IsEmpty() || B.{field}==Q.{field}", cpp)
        self.assertIn("RankBandPairOverlaps(A,B,OrderedRanks)", cpp)

    def test_gap_intersection_matches_exact_possible_pairs(self):
        for size in range(1, 7):
            last = size - 1
            for source, target in itertools.product([None, *range(size)], repeat=2):
                lowest = (target if target is not None else 0) - (source if source is not None else last)
                highest = (target if target is not None else last) - (source if source is not None else 0)
                actual = {t - s for s, t in itertools.product(range(size), repeat=2)
                          if (source is None or s == source) and (target is None or t == target)}
                self.assertEqual(set(range(lowest, highest + 1)), actual)


if __name__ == "__main__":
    unittest.main()
