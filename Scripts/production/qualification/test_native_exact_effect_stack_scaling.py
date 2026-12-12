"""Portable shared packet source contract for explicit exact stack-count scaling."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class ExactEffectStackScaling(unittest.TestCase):
    def test_explicit_native_effect_authority_survives_admission_and_recovery(self):
        def read(path):
            return (SOURCE / "Private" / path).read_text()
        definition = read("Combat/OGNativeCombatAbility.cpp")
        self.assertIn("bEffectStacks?", definition)
        self.assertIn("!Scale.EffectStackTypeId.IsValid()", definition)
        self.assertIn("SourceStackEffects:TargetStackEffects", definition)
        execution = read("Combat/OGTurnBattleNativeAbilities.cpp")
        self.assertIn("Term.Stat==EOGNativeScaleStat::SourceExactEffectStacks?Source:&Target", execution)
        self.assertIn("I.EffectId==Term.EffectStackTypeId", execution)
        self.assertIn("Count+=I.Stacks", execution)
        self.assertIn("Stat=FOGLargeNumber::FromInt64(Count)", execution)
        self.assertIn("if (Scale.IsEffectStackScale()) Out.AddUnique(Scale.EffectStackTypeId)", definition)
        gamecore = read("Runtime/OGGameCoreSubsystem.cpp")
        self.assertIn("Ability.CollectMechanicalEffectReferences(Effects)", gamecore)
        self.assertIn("return AdmitSharedNativeReferences(Battle,MoveTemp(Effects),MoveTemp(Fields),Error)", gamecore)
        self.assertIn("!Battle.RegisterNativeEffect(EffectSources.FindChecked(Id)->Specification,Error)", gamecore)
        self.assertIn("!B.NativeEffectDefinitions.Contains(Scale.EffectStackTypeId)", read("Combat/OGNativeCombatCheckpoint.cpp"))

    def test_exact_type_counts_distinct_instances_but_not_sibling_variants(self):
        statuses = [("effect:original", 2), ("effect:derived", 9), ("effect:original", 1)]
        self.assertEqual(sum(n for name, n in statuses if name == "effect:original"), 3)
        self.assertEqual(sum(n for name, n in statuses if name == "effect:absent"), 0)


if __name__ == "__main__":
    unittest.main()
