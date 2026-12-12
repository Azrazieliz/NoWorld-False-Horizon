"""Portable shared effect-state readiness ownership contract."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NativeEffectReadiness(unittest.TestCase):
    def test_exact_effect_dependency_joins_existing_gamecore_admission_and_recovery(self):
        def read(path):
            return (SOURCE / "Private" / path).read_text()
        gamecore = read("Runtime/OGGameCoreSubsystem.cpp")
        self.assertIn("Ability.CollectMechanicalEffectReferences(Effects)", gamecore)
        self.assertIn("return AdmitSharedNativeReferences(Battle,MoveTemp(Effects),MoveTemp(Fields),Error)", gamecore)
        self.assertIn("!Battle.RegisterNativeEffect(EffectSources.FindChecked(Id)->Specification,Error)", gamecore)
        definition = read("Combat/OGNativeCombatAbility.cpp")
        self.assertIn("for (const auto& Ready:SourceEffectReadiness) Out.AddUnique(Ready.EffectId)", definition)
        self.assertIn("SourceEffectReadiness==V.SourceEffectReadiness", definition)
        self.assertIn("ReadyEffects.Contains(Condition.EffectId)", definition)
        battle = read("Combat/OGTurnBattleNativeAbilities.cpp")
        self.assertIn("!NativeEffectDefinitions.Contains(Condition.EffectId)", battle)
        self.assertIn("HasNativeEffect(Source.UnitEntityId,Condition.EffectId,false)!=Condition.bRequirePresent", battle)
        self.assertIn("if (!Continuation) for (const auto& Condition:Definition->SourceEffectReadiness)", battle)
        checkpoint = read("Combat/OGNativeCombatCheckpoint.cpp")
        self.assertIn("!B.NativeEffectDefinitions.Contains(Condition.EffectId)", checkpoint)


if __name__ == "__main__":
    unittest.main()
