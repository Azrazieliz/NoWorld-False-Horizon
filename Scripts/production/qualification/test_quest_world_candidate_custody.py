"""Portable contract: native quest actions select exact currently effective evidence."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class QuestWorldCandidateCustody(unittest.TestCase):
    def test_native_candidate_selection_reuses_canonical_evidence_and_skips_future_rows(self):
        src = (ROOT / "Source/OfflineGame/Private/Narrative/OGNarrativeSessionSubsystem.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn("if (Event.WorldTick > Tick) continue;", src)
        self.assertNotIn("Canonical time precedes the saved quest evidence.", src)
        self.assertIn("if (!Subject.IsValid()) continue;", src)
        self.assertLess(src.index("FOGNarrativeService::MatchesQuestObjectiveEvidence(Event,Objective,Context.RulerId,State,Tick)"),
                        src.index("Eligible.Add(Event.EventId)"))

    def test_local_turn_in_preserves_exact_actual_interacting_world_context(self):
        src = (ROOT / "Source/OfflineGame/Private/Narrative/OGNarrativeSessionSubsystem.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn("LocalContext.RulerId != Context.RulerId", src)
        self.assertIn("LocalContext.InteractorEntityId != Context.InteractorEntityId", src)
        self.assertIn("Context = LocalContext;", src)
