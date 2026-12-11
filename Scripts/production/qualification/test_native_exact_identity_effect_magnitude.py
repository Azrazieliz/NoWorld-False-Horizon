"""Portable checks of the common Turn/World native effect magnitude producer."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGTurnBattleNativeEffects.cpp"


class NativeExactIdentityEffectMagnitude(unittest.TestCase):
    def test_flat_and_single_identity_preserve_exact_input(self):
        cpp = SOURCE.read_text()
        self.assertIn("if (NonzeroScales==1 && D.FlatMagnitude.IsZero() && IdentityScale)", cpp)
        self.assertIn("I.MagnitudePerStack=*IdentityScale;", cpp)
        self.assertIn("else if (NonzeroScales>0)", cpp)

    def test_exact_magnitude_precedes_stacks_and_barrier_settlement(self):
        cpp = SOURCE.read_text()
        application = cpp.split("I.MagnitudePerStack=D.FlatMagnitude;", 1)[1]
        settlement = application.index("Times(I.MagnitudePerStack,I.Stacks,I.BarrierRemaining,Error)")
        self.assertLess(application.index("I.MagnitudePerStack=*IdentityScale;"), settlement)
        self.assertLess(application.index("!I.MagnitudePerStack.HasValidExactEncoding() || I.MagnitudePerStack.GetSign()<0"), settlement)
        for stat in ("Attack", "Defense", "MaxHp"):
            self.assertLess(application.index(f"ScaleByBasisPoints(Stats.{stat},D.{stat}ScalingBps)"), settlement)


if __name__ == "__main__":
    unittest.main()
