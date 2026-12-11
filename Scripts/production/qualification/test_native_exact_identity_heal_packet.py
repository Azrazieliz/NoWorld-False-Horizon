"""Portable contract: one exact authored 100% scaling term isn't reprojected."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGTurnBattleNativeAbilities.cpp"


class NativeExactIdentityHealPacket(unittest.TestCase):
    def test_single_identity_preserves_exact_authored_magnitude(self):
        cpp = SOURCE.read_text()
        branch = cpp.split("bool FOGTurnBattle::ResolveNativePacketMagnitude", 1)[1]
        branch = branch.split("bool FOGTurnBattle::ExecuteNativePacketSlices", 1)[0]
        self.assertIn("const bool bIdentity=Packet.Scaling.Num()==1 && Packet.FlatAmount.IsZero() && Term.MultiplierBps==10000;", branch)
        self.assertIn("if (bIdentity) Amount=MoveTemp(Stat);", branch)
        self.assertIn("if (Amount.GetSign()<0)", branch)
        self.assertIn("else Amount=FOGLargeNumber::Add(Amount,FOGLargeNumber::ScaleByBasisPoints", branch)

    def test_same_exact_packet_amount_reaches_nominal_and_exceptional_settlement(self):
        cpp = SOURCE.read_text()
        execute = cpp.split("bool FOGTurnBattle::ExecuteNativePacketSlices", 1)[1]
        self.assertLess(execute.index("ResolveNativePacketMagnitude"),
                        execute.index("ApplyHealingMutating(Source.UnitEntityId,Id,Amount"))

    def test_exact_identity_feeds_native_and_ruler_damage(self):
        cpp = SOURCE.read_text()
        execute = cpp.split("bool FOGTurnBattle::ExecuteNativePacketSlices", 1)[1]
        self.assertLess(execute.index("ResolveNativePacketMagnitude"),
                        execute.index("Request.BaseDamage=Amount"))
        ruler = SOURCE.with_name("OGRulerTurnCommand.cpp").read_text()
        self.assertLess(ruler.index("ResolveNativePacketMagnitude"),
                        ruler.index("Request.BaseDamage = Amount"))


if __name__ == "__main__":
    unittest.main()
