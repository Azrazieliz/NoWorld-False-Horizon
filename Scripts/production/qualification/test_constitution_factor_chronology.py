from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Characters/OGCharacterConstitution.cpp"


class ConstitutionFactorChronologyTests(unittest.TestCase):
    def test_scoped_factor_possession_and_optional_emphasis_consume_distinct_proofs(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        factor = cpp.split("case EOGConstitutionConditionKind::Factor:", 1)[1]
        factor = factor.split("case EOGConstitutionConditionKind::Class:", 1)[0]
        self.assertIn("F.AcquiredWorldTick>Tick) continue", factor)
        self.assertIn("if (C.MinimumExpressionBps>0)", factor)
        self.assertIn('ListWorldEvents(F.FactorInstanceId,TEXT("factor.expression_changed")', factor)
        self.assertIn("Previous[0].WorldTick>Tick", factor)
        self.assertLess(factor.index("Match |= F.ExpressionWeightBps"), factor.index("!Match && bExpressionIndeterminate"))
        self.assertIn("AsOfWorldTick.IsSet()?&Observer:nullptr,AsOfWorldTick,&Store", cpp)
        self.assertIn("Evaluate(Physical,Projection,Error,&Observer,TOptional<int64>(Tick),Store)", cpp)
