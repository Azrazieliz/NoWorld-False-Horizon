"""Portable source contract for active-session draining after offline deferral."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SRC = (ROOT / "Source/OfflineGame/Private/Runtime/OGCanonicalClockRuntime.cpp").read_text()


def body(name):
    return SRC.split("::" + name + "(", 1)[1].split("\nbool FOGCanonicalClockRuntime::", 1)[0]


class DeferredActiveSessionTests(unittest.TestCase):
    def test_only_committed_active_progress_arms_deferred_work(self):
        advance = body("AdvanceSource")
        self.assertIn("!bOffline && Candidate.CurrentWorldTick > State.CurrentWorldTick", advance)
        latch = "if (bAdvancedActiveWorldTick) bActiveSessionHasAdvanced = true"
        self.assertIn(latch, advance)
        self.assertGreater(advance.index(latch),
                           advance.index("if (!Save("))
        self.assertIn("DrainDueActions(!bOffline && !bPaused && bActiveSessionHasAdvanced", advance)
        self.assertIn("bActiveSessionHasAdvanced = false", body("ResetOnlineAnchor"))
        self.assertIn("bActiveSessionHasAdvanced = false", body("CatchupOffline"))

    def test_same_session_can_drain_remaining_ready_actions_without_another_tick(self):
        self.assertIn(
            "if (WholeMilliseconds == 0) return !bPaused && bActiveSessionHasAdvanced"
            "\n        ? DrainDueActions(true, OutError) : true;",
            body("PumpOnline"),
        )
        drain = body("DrainDueActions")
        self.assertIn("Processed++ >= Policy.MaxDueActionsPerPump", drain)
        self.assertIn("!Action.bDeferredUntilActive || bCanResolveDeferred", drain)
        self.assertIn("Entry.Action.bDeferredUntilActive ? State.CurrentWorldTick", drain)


if __name__ == "__main__":
    unittest.main()
