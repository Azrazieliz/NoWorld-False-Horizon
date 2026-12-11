"""Portable call-path check for active authored NPC policy ownership."""
from pathlib import Path
import unittest

COMBAT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class NativeTurnPolicySourceLeaseTests(unittest.TestCase):
    def test_exact_policy_is_leased_from_preview_through_agent_release(self):
        agent = (COMBAT / "OGNativeTurnAgentComponent.cpp").read_text()
        source = agent.split("::ResolveOwnedSource(", 1)[1].split("::ReadCanonicalActorState(", 1)[0]
        self.assertIn("AcquireAssetConsumer", source)
        self.assertIn("AcquireConsumer(Kit->TurnPolicy.System,Kit->TurnPolicy.Id", source)
        self.assertLess(source.index("Lease->ValidateAsset(Path,Error)"), source.index("Explicit.LoadSynchronous()"))
        self.assertIn("ActivePolicyLease=MoveTemp(CandidatePolicyLease)", agent)
        release = agent.split("::ReleaseBattleUnit(", 1)[1].split("::ReadCanonicalPhase(", 1)[0]
        self.assertLess(release.index("ActivePolicy = nullptr"), release.index("ActivePolicyLease.Reset()"))
        encounter = (COMBAT / "OGNativeEncounterDefinition.cpp").read_text()
        self.assertIn("UOGNativeTurnPolicy::ResolveOwnedSource", encounter)
        self.assertNotIn("Agent->Policy.LoadSynchronous", encounter)


if __name__ == "__main__":
    unittest.main()
