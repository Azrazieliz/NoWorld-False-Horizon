"""Portable exact HP settlement through the existing neutral damage stages."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ExactNeutralDamagePacket(unittest.TestCase):
    def test_identity_factors_never_project_an_exact_flat_packet(self):
        cpp = (SOURCE / "Combat/OGCombatMath.cpp").read_text()
        branch = cpp.split("FOGDamageResolution FOGCombatMath::ResolveDamage", 1)[1]
        self.assertIn("FactorBps==10000?Value:FOGLargeNumber::ScaleByBasisPoints", branch)
        self.assertRegex(branch, r"if \(\!\(Result\.DefenseMultiplier==FOGLargeNumber::FromInt64\(1\)\)\)\s+Damage=FOGLargeNumber::Multiply")
        self.assertIn("Result.bExactArithmeticValid=FOGLargeNumber::TryMultiplyByInt64Exact", branch)
        self.assertIn("ResolveCrit(Attacker, Defender, CandidateRng, Bonuses)", branch)
        self.assertIn("if (Result.bExactArithmeticValid) Rng=CandidateRng;", branch)

    def test_arithmetic_failure_cannot_be_committed_as_a_miss(self):
        for file in ("OGTurnBattleNativeAbilities.cpp", "OGRulerTurnCommand.cpp", "OGTurnBattleLuminousBaseV6.cpp",
                     "OGTurnBattleLuminousAlterV1.cpp", "OGBattleReplay.cpp", "OGDiagnosticEncounter.cpp",
                     "OGDiagnosticCombatComponent.cpp"):
            with self.subTest(file=file):
                cpp = (SOURCE / "Combat" / file).read_text()
                self.assertIn("bExactArithmeticValid", cpp)


if __name__ == "__main__":
    unittest.main()
