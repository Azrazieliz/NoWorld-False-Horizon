"""Portable contract for knowledge-dependent authored quest guidance."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NarrativeQuestGuidanceKnowledge(unittest.TestCase):
    def test_native_source_guards_exact_location_and_preserves_early_clue(self):
        src = (ROOT / "Narrative/OGNarrativeService.cpp").read_text()
        guide = src.split("bool FOGNarrativeService::ReadQuestGuidance(", 1)[1].split(
            "bool FOGNarrativeService::ReadTrackedQuestId(", 1)[0]
        self.assertIn("Text=Quest.Guidance.Clue", guide)
        self.assertIn("AcceptedDefinition!=DefinitionHash(Quest)", guide)
        self.assertIn("TryReadLocationKnowledge(Ruler,Quest.Guidance.ExactLocationId", guide)
        self.assertIn("EOGLocationKnowledgeLevel::Located", guide)
        self.assertIn("Location.LatestGeometryWorldTick>Tick", guide)
        self.assertLess(guide.index("TryReadLocationKnowledge"), guide.index("ExactLocation=Location.LocationId"))

    def test_journal_never_projects_the_hidden_authoring_record(self):
        src = (ROOT / "Narrative/OGNarrativeSessionSubsystem.cpp").read_text()
        self.assertIn("Entry.Definition.Guidance=FOGNarrativeQuestGuidance()", src)
        self.assertIn("Entry.State.bExists && !Entry.State.bCompleted && !Entry.bExpired", src)
        self.assertIn("Service.ReadQuestGuidance(Definition,Context.RulerId", src)
        widget = (ROOT / "UI/OGGate12NativeRulerNarrative.cpp").read_text()
        self.assertIn("Quest->GuidanceText", widget)
        self.assertNotIn("Quest->Definition.Guidance", widget)
