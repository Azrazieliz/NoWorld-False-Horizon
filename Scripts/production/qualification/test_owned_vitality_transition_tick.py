from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class OwnedVitalityTransitionTickTests(unittest.TestCase):
    def test_exact_capacity_brackets_one_canonical_action(self):
        cpp = (SOURCE / "Combat/OGCombatVitalityService.cpp").read_text()
        project, rest = cpp.split("::ResolveOwnedMaximum(", 1)[1].split("::CaptureOwnedStatTransition(", 1)
        capture, append = rest.split("::AppendOwnedStatTransitionReceipt(", 1)
        self.assertIn("ValidateCurrentVersionAt(Store,Copy,WorldTick,Error)", project)
        self.assertIn("ReadAvailableAt(Item,WorldTick,Available,Error)", project)
        self.assertIn("ProjectCombatUnit(Unit,Error,TOptional<int64>(WorldTick))", project)
        self.assertIn("Out.WorldTick=WorldTick", capture)
        self.assertIn("Out.Prior.WorldTick>WorldTick", capture)
        self.assertIn("ResolvedMaximumBefore,Error,WorldTick)", capture)
        self.assertIn("Receipt.WorldTick!=Transition.WorldTick", append)
        self.assertIn("Maximum,Error,Receipt.WorldTick)", append)
        self.assertLess(append.index("Receipt.WorldTick!=Transition.WorldTick"),
                        append.index("Store.AppendWorldEvent("))
