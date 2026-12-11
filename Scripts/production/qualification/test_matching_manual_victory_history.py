"""Portable integration contract for matching a prior manual win independently of the latest win."""
from pathlib import Path
import unittest

SRC=Path(__file__).resolve().parents[3] / "Source/OfflineGame"

class MatchingManualVictoryHistory(unittest.TestCase):
    def test_paginated_history_rechecks_each_candidate_and_skips_nonmatching_wins(self):
        cpp=(SRC/"Private/Combat/OGCombatRewardDefinition.cpp").read_text()
        find=cpp.split("::FindMatchingManualTurnVictory(",1)[1].split("::ApplyCommittedVictory(",1)[0]
        self.assertIn("Store.IsWriteTransactionActive()",find)
        self.assertIn('Store.ListWorldEventsPage(Ruler,TEXT("combat.victory_resolved"),false,128,Before,Events,Next,Error)',find)
        for proof in ("Victory.PrimaryEntity!=Ruler","Victory.WorldTick>CurrentOpening.WorldTick",
                      "PriorEncounter.Equals(Encounter","Battle==CurrentBattle",
                      "Victory.EventId!=AuthoredVictoryReceiptId(Ruler,Battle)",
                      "Opening!=FOGCombatActionJournal::EncounterOpeningReceiptId(Battle)",
                      "Victory.RelatedEntities.Contains(Completion)",
                      "PreviousManualTurnOpeningSetupMatches(Store,CurrentOpening,Victory,Opening,true)",
                      "SeenCursors.Contains(Next.EventId)","Before=Next;"):
            self.assertIn(proof,find)
        self.assertNotIn("LastVictoryContextId(",find)
        self.assertLess(find.index("PreviousManualTurnOpeningSetupMatches("),find.index("Out=Victory;"))

    def test_actual_new_opening_retains_matching_receipt_separately_from_last_victory(self):
        cpp=(SRC/"Private/Runtime/OGGameCoreSubsystem.cpp").read_text()
        opening=cpp.split("FOGWorldEvent OpeningEvent;",1)[1].split("LastNativeBattleOutcome=",1)[0]
        self.assertLess(opening.index("FindMatchingManualTurnVictory("),opening.index("AppendWorldEvent(OpeningEvent"))
        self.assertIn('TEXT("previous_authored_victory_receipt_id")',opening)
        self.assertIn('TEXT("matching_manual_turn_victory_receipt_id")',opening)
        self.assertIn('TEXT("matching_manual_turn_opening_id")',opening)
        self.assertNotIn("SetPlayerTurnAutoEnabled(",opening)
