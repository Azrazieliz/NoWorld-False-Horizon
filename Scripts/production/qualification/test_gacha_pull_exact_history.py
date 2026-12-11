"""Portable wiring guard for valid, exact authored Gacha history."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Gacha/OGGachaService.cpp"


class GachaPullExactHistoryTests(unittest.TestCase):
    def test_paid_pull_serializes_authored_strings_and_exact_replay_numbers(self):
        text = SOURCE.read_text(encoding="utf-8").split("const int64 PaymentAmount=",1)[1]
        for field in ("banner", "identity", "version", "rarity", "payment_resource",
                      "payment_amount_exact", "payment_batch_id"):
            self.assertIn(f'Payload->SetStringField(TEXT("{field}")',text)
        self.assertIn('Payload->SetField(TEXT("seed"),MakeShared<FJsonValueNumberString>(LexToString(Seed)))',text)
        self.assertIn('Payload->SetField(TEXT("rng_draws"),MakeShared<FJsonValueNumberString>(LexToString(Rng.GetDrawCount())))',text)
        self.assertLess(text.index("if (!FJsonSerializer::Serialize("),text.index("Store.AppendWorldEvent(Event, Error)"))
        self.assertNotIn("Event.PayloadJson = FString::Printf",text)


if __name__ == "__main__":
    unittest.main()
