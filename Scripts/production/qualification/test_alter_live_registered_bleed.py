"""Portable distinction between actual active Bleed and exclusive source ownership."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGTurnBattleLuminousAlterV1.cpp"


class AlterLiveRegisteredBleed(unittest.TestCase):
    def test_allowed_bleed_includes_actual_registered_native_and_private_status(self):
        cpp = SOURCE.read_text()
        strike = cpp.split("auto Strike=", 1)[1]
        self.assertIn("D->Mechanic!=EOGNativeEffectMechanic::PeriodicDamage", strike)
        self.assertIn("D->MatchesSynergyFamily(BleedFamily)", strike)
        self.assertIn("Entry.Value.HemorrhageEndOwnerAction.FindRef(Id)>=Entry.Value.OwnerActions", strike)
        self.assertIn("Entry.Value.WoundExpiryOwnerAction.FindRef(Id)>=Entry.Value.OwnerActions", strike)
        self.assertIn("if(bHadActiveBleed) StrikeRates.DefensePenetrationBps+=1200", strike)
        self.assertIn("if(bHadActiveBleed)", strike)

    def test_only_pursuit_requires_exact_source_owned_bleed(self):
        cpp = SOURCE.read_text()
        strike = cpp.split("auto Strike=", 1)[1]
        self.assertIn("IsNativeEffectExclusivelyOwned(*D,I,Source.UnitEntityId)", strike)
        self.assertIn("RegisterPursuitOnDefeat(Id,Actual,bHadOwnedBleed)", strike)
        self.assertIn("if (!bHadActiveBleed)", strike)


if __name__ == "__main__":
    unittest.main()
