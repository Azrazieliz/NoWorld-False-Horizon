"""Portable contract: all payable paths quote the same canonical wallet tick."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class GachaQuotePaymentClock(unittest.TestCase):
    def test_exact_timestamp_is_applied_to_each_payment_form(self):
        src = (ROOT / "Source/OfflineGame/Private/Gacha/OGGachaBatchPreview.cpp").read_text(
            encoding="utf-8"
        )
        for form in ("BatchTicketId,Known,Line.Balance", "Ticket,Known,Line.Balance",
                     "Banner.CurrencyId,CurrencyKnown,Currency.Balance"):
            with self.subTest(form=form):
                self.assertIn(f"Store.TryReadResourceBalance(Ruler,{form},Error,Tick)", src)
        self.assertIn("BuildBatchPreview(Banner,Ruler,Tick,Count,Current,Error", src)
        self.assertIn("PullBatchInternal(Banner,Ruler,Tick,Seed,Count", src)
