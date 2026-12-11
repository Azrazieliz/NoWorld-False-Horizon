"""Portable source contract for all Director timing versus execution decisions."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"
SRC = (ROOT / "World/OGWorldDirectorService.cpp").read_text()


class DirectorTimingExecutionCustodyTests(unittest.TestCase):
    def test_generic_and_native_timing_do_not_reassign_execution_provenance(self):
        delay = SRC.split("::DelayScheduleWithinAuthoredBound(", 1)[1].split(
            "::ActivateDueContent(", 1)[0]
        self.assertIn("!ProposedResolver.IsNone() && ProposedResolver != PreviousResolver", delay)
        self.assertNotIn("Schedule.DecisionProvenanceJson = DecisionProvenanceJson", delay)
        self.assertIn("Schedule.TemplateId.IsValid() && !bNativeNavigation", delay)
        self.assertIn("Schedule.DecisionProvenanceJson = MoveTemp(InitialProvenance)", delay)
        self.assertIn("*DecisionProvenanceJson", delay)
        self.assertIn('TEXT("world_director.delayed")', delay)

    def test_exact_native_fixture_covers_non_template_without_rerouting(self):
        test = (ROOT / "Tests/OGRealityTimeDirectorTests.cpp").read_text()
        self.assertIn('TEXT("Uncomposed timing cannot take over a different resolver")', test)
        self.assertIn("Delayed.DecisionProvenanceJson, Born.DecisionProvenanceJson", test)


if __name__ == "__main__":
    unittest.main()
