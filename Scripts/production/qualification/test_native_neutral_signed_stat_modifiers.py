"""Portable contract: neutral native modifiers never round the settled stat."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGTurnBattleNativeEffects.cpp"


class NativeNeutralSignedStatModifiers(unittest.TestCase):
    def test_explicit_cancellation_does_not_project_attack_or_signed_defense(self):
        cpp = SOURCE.read_text()
        projection = cpp.split("struct FContribution", 1)[1].split("case EOGNativeEffectStat::Speed", 1)[0]
        self.assertIn("const bool bIdentity=Multiplier==10000 && Pair.Value.Flat==0;", projection)
        self.assertIn("if (bIdentity) return Base;", projection)
        self.assertIn("Result.Defense=SignedLarge(Result.Defense);", projection)
        self.assertIn("Result.Attack=Attack.GetSign()<0?FOGLargeNumber():Attack;", projection)


if __name__ == "__main__":
    unittest.main()
