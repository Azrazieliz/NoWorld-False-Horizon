"""Portable contract and exact reference for authored nominal HP payment."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NonlethalHpCost(unittest.TestCase):
    def test_exact_cost_is_packaged_applied_once_and_not_guessed_as_refundable(self):
        def read(path):
            return (SOURCE / "Private/Combat" / path).read_text()
        definition = read("OGNativeCombatAbility.cpp")
        self.assertIn("SourceNonlethalHpCost==V.SourceNonlethalHpCost", definition)
        self.assertIn("ResourceCosts.IsEmpty() && SourceNonlethalHpCost.IsZero()", definition)
        runtime = read("OGTurnBattleNativeAbilities.cpp")
        self.assertIn("TrySubtract(Source.CurrentHp,Cost,Remaining)", runtime)
        self.assertIn("Remaining.GetSign()<=0", runtime)
        self.assertIn("if (!AlreadyPaid && !ResolveNonlethalHpPayment", runtime)
        pay = runtime.split("::SpendNativeAbilityCosts(", 1)[1].split("::GrantNativeAbilityResources(", 1)[0]
        self.assertIn("Source.CurrentHp=MoveTemp(Remaining)", pay)
        self.assertNotIn("ApplyDamage", pay)
        self.assertIn("bRefundCostsOnCancel && !Ability.SourceNonlethalHpCost.IsZero()",
                      read("OGWorldAbilityDefinition.cpp"))

    def test_reference_exact_tiny_and_large_costs(self):
        def pay(hp, cost):
            return hp - cost if 0 <= cost < hp else None
        self.assertEqual(pay(10**120 + 1, 10**120), 1)
        self.assertEqual(pay(10**120 + 1, 1), 10**120)
        self.assertIsNone(pay(10**120, 10**120))
        self.assertIsNone(pay(1, 2))


if __name__ == "__main__":
    unittest.main()
