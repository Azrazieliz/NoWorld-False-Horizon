"""Portable contract: unavailable follow-ups do not interrupt an accepted World action."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class WorldCancelDestinationReadiness(unittest.TestCase):
    def test_existing_follow_up_readiness_precedes_cancel(self):
        cpp = (SOURCE / "Private/World/OGStartingRegionPresentation.cpp").read_text()
        body = lambda name: cpp.split("::" + name + "(", 1)[1].split("\nvoid ", 1)[0]
        dodge = body("DodgePressed")
        self.assertLess(dodge.index("Now < NextDodgeAllowedSeconds"), dodge.index("PrepareActionCancel"))
        switch = body("RequestPartySwitch")
        self.assertLess(switch.index("PartyRuntime->CanSwitchTo(SlotIndex)"), switch.index("PrepareActionCancel"))
        self.assertLess(switch.index("Combat->IsSuspended()"), switch.index("PrepareActionCancel"))
        qte = body("TriggerQteFromHud")
        for gate in ("PartyRuntime->CanTriggerQte(SlotIndex)", "Combat->CanAcceptQte"):
            self.assertLess(qte.index(gate), qte.index("PrepareActionCancel"))

    def test_party_preflight_and_mutators_share_the_same_conditions(self):
        cpp = (SOURCE / "Private/Combat/OGWorldActionRuntime.cpp").read_text()
        self.assertIn("!bStateAllowsSwitch || !CanSwitchTo(SlotIndex)", cpp)
        self.assertIn("if (!CanTriggerQte(SlotIndex)) return false;", cpp)


if __name__ == "__main__":
    unittest.main()
