"""Portable contract for an authored, operation-local effect Rank bypass."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class RankEffectBypass(unittest.TestCase):
    def test_only_admitted_hostile_application_bypasses_its_selected_rank_channel(self):
        def read(path):
            return (SOURCE / path).read_text()
        header = read("Public/Effects/OGNativeEffectTypes.h")
        self.assertIn("BlueprintReadOnly) FString RankChannelBypassSourceReference;", header)
        definition = read("Private/Effects/OGNativeCombatEffect.cpp")
        self.assertIn("RankChannelBypassSourceReference==V.RankChannelBypassSourceReference", definition)
        self.assertIn("return Operation==EOGNativeEffectOperation::Apply || IsComposedApplication();", header)
        self.assertIn("!IsEffectApplication() || bToSource || RankChannelBypassSourceReference.TrimStartAndEnd().IsEmpty()", definition)
        self.assertIn("Effect->bBeneficial && !Operation.RankChannelBypassSourceReference.IsEmpty()",
                      read("Private/Combat/OGTurnBattleNativeAbilities.cpp"))
        runtime = read("Private/Combat/OGTurnBattleNativeEffects.cpp")
        canon, apply = runtime.split("else if (Op.Operation==EOGNativeEffectOperation::Apply)", 1)
        self.assertNotIn("RankChannelBypassSourceReference", canon)
        self.assertIn("Op.RankChannelBypassSourceReference.IsEmpty() &&\n                    !ResolveRankSuppressionMultiplier(Action.SourceUnitId,TargetId,RankChannel", apply)
        self.assertIn("Op.ApplicationChanceBps)*Penetration/10000", apply)
        composition = read("Private/Combat/OGTurnBattleEffectComposition.cpp")
        self.assertIn("(Stealing || !Destination->bBeneficial) && Action.SourceUnitId!=TargetId && Op.RankChannelBypassSourceReference.IsEmpty()", composition)
        self.assertLess(composition.index("ResolveRankSuppressionMultiplier("), composition.index("FOGCombatMath::RollBasisPoints"))


if __name__ == "__main__":
    unittest.main()
