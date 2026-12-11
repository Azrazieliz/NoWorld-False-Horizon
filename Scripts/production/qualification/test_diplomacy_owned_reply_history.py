"""Portable contract for directional retained diplomacy history and confirmation."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/World/OGRulerDiplomacyService.cpp").read_text()


class DiplomacyOwnedReplyHistory(unittest.TestCase):
    def test_page_history_before_limit_then_check_ordered_parties(self):
        reader = SOURCE.split("bool FOGRulerDiplomacyService::ReadRecentReplies(", 1)[1].split(
            "bool FOGRulerDiplomacyService::Review(", 1)[0]
        self.assertIn("Store.ListWorldEventsPage(Other,ProposalEvent,false,64,Cursor,Events,Next,Error)", reader)
        self.assertIn("MatchesDiplomacyParties(Event,Ruler,Own,Other", reader)
        self.assertIn("if (Out.Num()==3) return true;", reader)
        self.assertIn("Next.WorldTick>Cursor.WorldTick", reader)
        self.assertNotIn("ListWorldEvents(Other,ProposalEvent,false,20", reader)

    def test_replay_checks_exact_same_action_and_never_uses_another_party_reply(self):
        proof = SOURCE.split("bool MatchesDiplomacyParties(", 1)[1].split("}", 1)[0]
        self.assertIn("Event.PrimaryEntity==Ruler", proof)
        self.assertIn("From==Own.ToString()", proof)
        self.assertIn("To==Other.ToString()", proof)
        replay = SOURCE.split("bool FOGRulerDiplomacyService::Confirm(", 1)[1].split(
            "FOGRulerDiplomacyReview Fresh;", 1)[0]
        for marker in ('Previous.EventId!=Request', 'MatchesDiplomacyParties(Previous,Reviewed.RulerId',
                       'Proof->TryGetStringField(TEXT("command"),Command)', 'Command!=ActionKey(Reviewed.Action)'):
            self.assertIn(marker, replay)
