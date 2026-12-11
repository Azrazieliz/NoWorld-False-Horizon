"""Portable call-path check for approved native ability sources in turn rules."""
from pathlib import Path
import unittest

PRIVATE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NativeOpponentAbilitySourceLeaseTests(unittest.TestCase):
    def test_authored_rule_ability_is_leased_before_load_and_handed_to_battle(self):
        agent = (PRIVATE / "Combat/OGNativeTurnAgentComponent.cpp").read_text()
        bind = agent.split("::ConfigureBattleUnit(", 1)[1].split("::RetryDecision(", 1)[0]
        self.assertIn("CandidatePolicyLease->ValidateAsset(Path,SourceError)", bind)
        self.assertIn("AcquireAssetConsumer(Rule.NativeAbility.Get(),Host,SourceError,true)", bind)
        self.assertLess(bind.index("SourceLease->ValidateAsset(Path,SourceError)"), bind.index("Rule.NativeAbility.LoadSynchronous()"))
        self.assertIn("FSoftObjectPath(Ability)!=Path", bind)
        self.assertLess(bind.index("RuleAbilityLeases.Add(MoveTemp(SourceLease))"), bind.index("ConfigureOwnedNativeAbilities(UnitId"))
        core = (PRIVATE / "Runtime/OGGameCoreSubsystem.cpp").read_text().split("::ConfigureOwnedNativeAbilities(", 1)[1]
        self.assertIn("AcquireAssetConsumer", core)
        self.assertIn("PinEncounterDefinitions(Candidate,PublishedConsumers", core)


if __name__ == "__main__":
    unittest.main()
