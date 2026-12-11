"""Portable source contract for authored quest closures."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text()


class QuestClosureEventRule(unittest.TestCase):
    def test_retained_cause_is_type_and_role_specific(self):
        verify = SOURCE.split("bool VerifySavedQuestClosure(", 1)[1].split("bool LoadQuest(", 1)[0]
        self.assertIn("Cause.EventType!=Rule->EventType", verify)
        self.assertIn("Rule->bSubjectIsRuler ? Ruler : Subject", verify)

    def test_failed_and_missed_journal_use_matching_installed_definition(self):
        code = SOURCE.split("bool FOGNarrativeService::ReconcileQuestLifecycle(", 1)[1].split("bool FOGNarrativeService::ReadQuestExpiration", 1)[0]
        self.assertIn("Out.bFailed && Hash==DefinitionHash(Quest)", code)
        self.assertIn('TEXT("quest_failed"),CauseTick,Error,&Quest.ExpirationEvent', code)
        self.assertIn('TEXT("quest_missed"),CauseTick,Error,Rule', code)
        self.assertIn("Hash==DefinitionHash(Quest) ? &Quest.ExpirationEvent : nullptr", code)
