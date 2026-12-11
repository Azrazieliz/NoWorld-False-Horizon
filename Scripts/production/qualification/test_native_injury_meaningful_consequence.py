"""Portable distinction between an injury operation and a changed World state."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NativeInjuryMeaningfulConsequence(unittest.TestCase):
    def test_exact_repeat_is_not_a_persistent_injury_change(self):
        cpp = (SOURCE / "Private/Runtime/OGFoundationCharacterRuntime.cpp").read_text()
        branch = cpp.split("bool FOGFoundationCharacterRuntime::SetInjury", 1)[1]
        duplicate = branch.index("FName(*PreviousState)==Injury && PreviousSeverity==Severity")
        self.assertLess(branch.index("PriorTick > Tick"), duplicate)
        self.assertLess(duplicate, branch.index("AddHistory(State, Severity == 0"))
        header = (SOURCE / "Public/Runtime/OGFoundationCharacterRuntime.h").read_text()
        self.assertIn("bool bOnlyOnStateChange=false", header)

    def test_native_operation_retains_no_change_receipt_but_not_false_chronicle(self):
        cpp = (SOURCE / "Private/Combat/OGCanonicalCombatOperations.cpp").read_text()
        self.assertIn("EventId,Tick,Error,true)", cpp)
        self.assertIn("Changed=FName(*Before)!=FName(*After) || BeforeSeverity!=AfterSeverity", cpp)
        self.assertIn('TEXT("injury_unchanged")', cpp)
        self.assertIn("Event.bChronicleEligible=Changed", cpp)
        self.assertIn("!Store.AppendWorldEvent(Event,Error)", cpp)


if __name__ == "__main__":
    unittest.main()
