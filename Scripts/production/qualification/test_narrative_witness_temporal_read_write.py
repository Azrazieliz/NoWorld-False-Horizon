from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative"


class NarrativeWitnessTemporalAuthorityTests(unittest.TestCase):
    def test_future_latest_snapshot_is_unavailable_to_read_but_never_replaceable(self):
        knowledge = (SOURCE / "OGNarrativeKnowledge.cpp").read_text()
        read = knowledge.split("bool ReadWitnessedFact(", 1)[1].split("bool ReviewSubjectFacts(", 1)[0]
        self.assertIn("if (Out.UpdatedWorldTick > Tick)", read)
        self.assertIn("Access == EWitnessFactAccess::CheckWrite", read)
        self.assertIn("bFound = false;", read)
        self.assertIn("Out = FOGKnowledgeFactRecord();", read)

    def test_narrative_preview_distinguishes_condition_and_effect(self):
        knowledge = (SOURCE / "OGNarrativeKnowledge.cpp").read_text()
        service = (SOURCE / "OGNarrativeService.cpp").read_text()
        self.assertIn("MissingRequired ? EWitnessFactAccess::AsOfRead : EWitnessFactAccess::CheckWrite", knowledge)
        self.assertIn("OldValue,Row,Error,EWitnessFactAccess::CheckWrite", knowledge)
        self.assertIn("OldValue,Previous,Error,EWitnessFactAccess::CheckWrite", service)
