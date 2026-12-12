"""Portable checks of the common Turn/World native effect magnitude producer."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGTurnBattleNativeEffects.cpp"


class NativeExactIdentityEffectMagnitude(unittest.TestCase):
    def test_flat_and_single_identity_preserve_exact_input(self):
        cpp = SOURCE.with_name("OGTurnBattleReactionEvidence.cpp").read_text().split("bool FOGTurnBattle::ResolveNativeEffectMagnitude", 1)[1]
        self.assertIn("Amount=Definition.FlatMagnitude", cpp)
        self.assertIn("if (Count==1 && Definition.FlatMagnitude.IsZero() && Identity) Amount=*Identity;", cpp)
        self.assertIn("else if (Count>0)", cpp)
        self.assertIn("Definition.ReactionScalingBps==10000?&Reaction:nullptr", cpp)

    def test_exact_magnitude_precedes_stacks_and_barrier_settlement(self):
        cpp = SOURCE.read_text()
        application = cpp.split("ResolveNativeEffectMagnitude(D,Action,I.MagnitudePerStack,Error)", 1)[1]
        settlement = application.index("Times(I.MagnitudePerStack,I.Stacks,I.BarrierRemaining,Error)")
        self.assertLess(application.index("!I.MagnitudePerStack.HasValidExactEncoding() || I.MagnitudePerStack.GetSign()<0"), settlement)
        producer = SOURCE.with_name("OGTurnBattleReactionEvidence.cpp").read_text().split("bool FOGTurnBattle::ResolveNativeEffectMagnitude", 1)[1]
        validity = producer.index("!Amount.HasValidExactEncoding() || Amount.GetSign()<0")
        self.assertLess(producer.index("Amount=*Identity"), validity)
        for stat in ("Attack", "Defense", "MaxHp"):
            self.assertLess(producer.index(f"ScaleByBasisPoints(Stats.{stat},Definition.{stat}ScalingBps)"), validity)
        self.assertLess(producer.index("ScaleByBasisPoints(Reaction,Definition.ReactionScalingBps)"), validity)


if __name__ == "__main__":
    unittest.main()
