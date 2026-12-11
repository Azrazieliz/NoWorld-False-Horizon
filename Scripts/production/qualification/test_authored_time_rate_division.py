"""Portable exact-rational oracle and source contract for authored local slowdown."""
from fractions import Fraction
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame"
MAX_I64 = (1 << 63) - 1


class AuthoredTimeRateDivisionTests(unittest.TestCase):
    def test_runtime_uses_exact_cancellation_and_durable_transition(self):
        src = (ROOT / "Private/Runtime/OGCanonicalClockRuntime.cpp").read_text(encoding="utf-8")
        body = src.split("::SetLocalTurnBattle(", 1)[1]
        self.assertIn("OGCheckedTimeProjection::TryDivideRate(", body)
        self.assertIn("Integer(Restore, TEXT(\"numerator\"), Domain.RateNumerator)", body)
        self.assertLess(body.index("Store.BeginTransaction("), body.index("Store.TryReadTimeDomain("))
        self.assertLess(body.index("Domain.LocalEpochTick = Local.LocalTick"),
                        body.index("if (!Time.SaveTimeDomain("))
        helper = (ROOT / "Public/Math/OGCheckedTimeProjection.h").read_text(encoding="utf-8")
        helper = helper.split("bool TryDivideRate(", 1)[1]
        self.assertLess(helper.index("std::gcd(Numerator, Denominator)"),
                        helper.index("std::gcd(Numerator, Divisor)"))
        self.assertLess(helper.index("std::gcd(Numerator, Divisor)"),
                        helper.index("std::numeric_limits<T>::max()/Divisor"))

    def test_distinguishes_false_intermediate_overflow_from_real_storage_limit(self):
        for numerator, denominator, divisor, expected in (
                (2, MAX_I64, 2, (1, MAX_I64)),
                (3, MAX_I64, 3, (1, MAX_I64)),
                (MAX_I64, MAX_I64, 2, (1, 2)),
                (6, 9, 4, (1, 6)),
                (1, MAX_I64, 2, None)):
            exact = Fraction(numerator, denominator) / divisor
            persisted = (exact.numerator, exact.denominator) if exact.denominator <= MAX_I64 else None
            self.assertEqual(persisted, expected)


if __name__ == "__main__":
    unittest.main()
