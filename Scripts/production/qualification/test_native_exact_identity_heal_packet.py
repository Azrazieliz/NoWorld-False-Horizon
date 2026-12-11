"""Portable contract: one exact authored 100% health term isn't reprojected."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGTurnBattleNativeAbilities.cpp"


class NativeExactIdentityHealPacket(unittest.TestCase):
    def test_only_single_identity_heal_preserves_exact_nominal_health(self):
        cpp = SOURCE.read_text()
        branch = cpp.split("bool FOGTurnBattle::ResolveNativePacketMagnitude", 1)[1]
        branch = branch.split("bool FOGTurnBattle::ExecuteNativePacketSlices", 1)[0]
        self.assertIn("Packet.Effect==EOGNativeAbilityEffect::Healing &&", branch)
        self.assertIn("Packet.Scaling.Num()==1 && Packet.FlatAmount.IsZero() && Term.MultiplierBps==10000", branch)
        for stat in ("MaxHp", "TargetCurrentNominalHp", "TargetMissingNominalHp"):
            self.assertIn(f"Term.Stat==EOGNativeScaleStat::{stat}", branch)
        self.assertIn("if (bExactNominalIdentity) Amount=MoveTemp(Stat);", branch)
        self.assertIn("else Amount=FOGLargeNumber::Add(Amount,FOGLargeNumber::ScaleByBasisPoints", branch)

    def test_same_exact_packet_amount_reaches_nominal_and_exceptional_settlement(self):
        cpp = SOURCE.read_text()
        execute = cpp.split("bool FOGTurnBattle::ExecuteNativePacketSlices", 1)[1]
        self.assertLess(execute.index("ResolveNativePacketMagnitude"),
                        execute.index("ApplyHealingMutating(Source.UnitEntityId,Id,Amount"))


if __name__ == "__main__":
    unittest.main()
