"""Portable contract: a narrative quote uses the same canonical moment as settlement."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class NarrativeQuoteAsOf(unittest.TestCase):
    def test_choice_conditions_ignore_newer_events_without_masking_prior_evidence(self):
        src = (ROOT / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn("FindNarrativeEventAsOf(Store,Rule,Context.RulerId,Context.SubjectId,Tick,Witness,Error)", src)
        self.assertNotIn("Store.ListWorldEvents(Subject,Rule.EventType,false,1,Events,Error)", src)
        self.assertIn("if (Witness.EventId.IsValid()) StampEvent(Stamp,Witness);", src)

    def test_wallet_quote_uses_its_action_clock(self):
        src = (ROOT / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn("Store.TryReadResourceBalance(Ruler,Key,Found,Row.BalanceBefore,Error,Tick)", src)
        self.assertIn("Resources(Store,C.RulerId,*Effects,Locks,Tick,Stamp,Out,Error)", src)
