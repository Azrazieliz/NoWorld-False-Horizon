"""Portable contract: approved Martyr Crown speed and genuine defeat teardown."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class AlterCrownSpeedAndDefeat(unittest.TestCase):
    def test_crown_reaches_real_prospective_turn_schedule(self):
        cpp = (SOURCE / "OGTurnBattleLuminousHooks.cpp").read_text()
        schedule = cpp.split("void FOGTurnBattle::ApplyLuminousBeforeSchedule", 1)[1]
        schedule = schedule.split("void FOGTurnBattle::ApplyLuminousAfterOwnerAction", 1)[0]
        self.assertIn("bCastingCrown || bActiveCrown", schedule)
        self.assertIn("Alter->OwnerActions+1<=Alter->MartyrStanceExpires", schedule)
        self.assertIn("(AuthoredDelay/11200)*10000+(AuthoredDelay%11200)*10000/11200", schedule)
        delay = 11201
        self.assertEqual((delay//11200)*10000 + (delay%11200)*10000//11200, delay*10000//11200)
        battle = (SOURCE / "OGTurnBattle.cpp").read_text()
        self.assertLess(battle.index("M->BeforeSchedule"), battle.index("Source->NextActionValue=AuthoredNext"))

    def test_actual_defeat_removes_only_stance_before_any_revival(self):
        cpp = (SOURCE / "OGTurnBattleLuminousHooks.cpp").read_text()
        defeat = cpp.split("void FOGTurnBattle::ResolveLuminousDefeat", 1)[1]
        end = defeat.index("TryResolveApprovedLuminousBaseRevival")
        self.assertIn("Alter->MartyrStanceExpires=INDEX_NONE;", defeat[:end])
        self.assertIn("Alter->bMartyrNextFinisherPending=false;", defeat[:end])
        self.assertNotIn("MartyrMomentum", defeat[:end])


if __name__ == "__main__":
    unittest.main()
