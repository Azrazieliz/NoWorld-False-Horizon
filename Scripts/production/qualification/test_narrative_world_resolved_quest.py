"""Portable contract for a quest independently resolved by its real World event."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NarrativeWorldResolvedQuest(unittest.TestCase):
    def test_world_resolution_uses_existing_cause_and_never_awards_player_completion(self):
        src = (SRC / "Narrative/OGNarrativeService.cpp").read_text()
        self.assertIn("Out.bResolvedByWorld = P.Status == EOGProjectStatus::Cancelled", src)
        self.assertIn('TEXT("quest_resolved_by_world")', src)
        lifecycle = src.split("bool FOGNarrativeService::ReconcileQuestLifecycle(", 1)[1].split(
            "bool FOGNarrativeService::ReadQuestExpiration(", 1)[0]
        self.assertIn("FindFirstQuestClosure", lifecycle)
        self.assertIn("Quest.bWorldResolvesOnExpiration ? EOGProjectStatus::Cancelled", lifecycle)
        self.assertNotIn("CompletionEffects", lifecycle)
        self.assertIn("Out.Quest.bFailed || Out.Quest.bResolvedByWorld", src)

    def test_actual_journal_and_chronicle_distinguish_resolution_from_failure(self):
        session = (SRC / "Narrative/OGNarrativeSessionSubsystem.cpp").read_text()
        self.assertIn("Entry.State.bFailed || Entry.State.bResolvedByWorld", session)
        self.assertIn("if (!bMissed && !Entry.State.bResolvedByWorld) continue;", session)
        self.assertIn("RESOLVED IN THE WORLD", (SRC / "UI/OGGate12NativeRulerNarrative.cpp").read_text())
        self.assertIn("Quest resolved in the World", (SRC / "Narrative/OGNarrativeChronicle.cpp").read_text())
