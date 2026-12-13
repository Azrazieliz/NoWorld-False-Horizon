"""Portable wiring guard for turn-in authority over already credited events."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp"


class QuestRewardEvidenceTests(unittest.TestCase):
    def test_completion_and_advancement_share_the_event_eligibility_predicate(self):
        text = SOURCE.read_text(encoding="utf-8")
        proof = text.split("bool FOGNarrativeService::MatchesQuestObjectiveEvidence(", 1)[1].split("bool FOGNarrativeService::Preview(", 1)[0]
        for condition in ("Event.EventType==Objective.Event.EventType", "EventRoleMatches(Event,Objective.Event,Subject)",
                          "Event.WorldTick<=AsOf", "Objective.bAllowHistoricalEvents",
                          "!Baseline->Contains(Event.EventId)", "State.StartedWorldTick"):
            self.assertIn(condition, proof)
        preview = text.split("bool FOGNarrativeService::Preview(", 1)[1].split("bool FOGNarrativeService::Apply(", 1)[0]
        self.assertIn("MatchesQuestObjectiveEvidence(E,O,C.RulerId,Out.Quest,Tick)", preview)
        completion = preview.split("Incomplete objective:", 1)[1]
        for required in ("Store.TryReadWorldEvent(Id,Found,Event,Error)", "Out.Quest.UpdatedWorldTick",
                         "StampEvent(Stamp,Event)"):
            self.assertLess(completion.index(required), completion.index("Effects=Selected?&Selected->Effects:&Q->CompletionEffects"))
        apply = text.split("bool FOGNarrativeService::Apply(", 1)[1]
        self.assertLess(apply.index("if (!Preview("), apply.index("Store.SetResourceBalance("))
        self.assertIn("Event.EventId!=Id", completion)
        self.assertIn("MatchesQuestObjectiveEvidence(Event,O,C.RulerId,Out.Quest,Out.Quest.UpdatedWorldTick)", completion)


if __name__ == "__main__":
    unittest.main()
