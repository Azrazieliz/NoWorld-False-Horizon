"""Portable contract for a packet-local, source-authored damage Rank bypass."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class RankDamageBypass(unittest.TestCase):
    def test_only_exact_authored_damage_packet_bypasses_its_rank_query(self):
        def read(path):
            return (SOURCE / path).read_text()
        header = read("Public/Combat/OGNativeCombatAbility.h")
        self.assertIn("BlueprintReadOnly) FString RankDamageBypassSourceReference;", header)
        definition = read("Private/Combat/OGNativeCombatAbility.cpp")
        self.assertIn("RankDamageBypassSourceReference==V.RankDamageBypassSourceReference", definition)
        self.assertIn("Packet.Effect!=EOGNativeAbilityEffect::Damage || Packet.RankDamageBypassSourceReference.TrimStartAndEnd().IsEmpty()", definition)
        runtime = read("Private/Combat/OGTurnBattleNativeAbilities.cpp")
        self.assertIn("if (Packet.RankDamageBypassSourceReference.IsEmpty() &&\n            !ResolveRankSuppressionMultiplier(Source.UnitEntityId,Id,OGRankSuppressionChannels::Damage()", runtime)
        self.assertIn("ResolveDamage(Request,Attacker,GetNativeEffectiveStats(Id),Rng)", runtime)


if __name__ == "__main__":
    unittest.main()
