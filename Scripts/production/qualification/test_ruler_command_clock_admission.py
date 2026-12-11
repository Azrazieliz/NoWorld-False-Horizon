"""Portable contract: the projection and native mutation share authored admission."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class RulerCommandClockAdmission(unittest.TestCase):
    def test_exact_common_admission(self):
        source = (SOURCE / "Combat/OGRulerTurnCommand.cpp").read_text()
        helper, mutation = source.split("bool FOGTurnBattle::ApplyRulerCommand", 1)
        self.assertIn("MaxUses > 0 && Used >= MaxUses", helper)
        self.assertIn("Ready > State.ResolvedOrdinaryTurns", helper)
        self.assertIn("OGCheckedCombatClock::TryAdd", helper)
        self.assertLess(mutation.index("Definition.TryReadClockAdmission"), mutation.index("LastNativeReactions.Reset()"))

    def test_projection_cannot_offer_unrepresentable_rearm(self):
        source = (SOURCE / "Runtime/OGGameCoreRulerTurnCommands.cpp").read_text()
        self.assertIn("if (!Definition.TryReadClockAdmission(State,NextUses,NextReadyAt,Out.Reason)) return true;", source)


if __name__ == "__main__":
    unittest.main()
