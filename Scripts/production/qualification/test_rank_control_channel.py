"""Portable source contract for routing explicitly authored control effects."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class RankControlChannel(unittest.TestCase):
    def test_scoped_channel_is_admitted_bound_and_executed(self):
        def read(path):
            return (SOURCE / path).read_text()
        header = read("Public/Effects/OGNativeEffectTypes.h")
        self.assertIn("bUseControlRankChannel=false", header)
        definition = read("Private/Effects/OGNativeCombatEffect.cpp")
        self.assertIn("bUseControlRankChannel && (Operation!=EOGNativeEffectOperation::Apply || bToSource)", definition)
        self.assertIn("bUseControlRankChannel==V.bUseControlRankChannel", definition)
        binding = read("Private/Combat/OGTurnBattleNativeAbilities.cpp")
        self.assertIn("Operation.bUseControlRankChannel && Effect->bBeneficial", binding)
        runtime = read("Private/Combat/OGTurnBattleNativeEffects.cpp")
        apply = runtime.split("else if (Op.Operation==EOGNativeEffectOperation::Apply)", 1)[1]
        self.assertIn("Op.bUseControlRankChannel?OGRankSuppressionChannels::Control():OGRankSuppressionChannels::EffectPenetration()", apply)
        self.assertIn("TargetId,RankChannel,Penetration,Error", apply)


if __name__ == "__main__":
    unittest.main()
