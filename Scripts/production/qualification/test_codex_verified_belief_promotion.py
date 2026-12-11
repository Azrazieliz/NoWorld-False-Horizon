"""Portable contract for evidence-driven promotion of established Codex records."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative"


class CodexVerifiedBeliefPromotion(unittest.TestCase):
    def test_existing_entry_requires_stronger_authored_belief_and_causal_commit(self):
        src = (ROOT / "OGNarrativeKnowledge.cpp").read_text()
        review = src.split("bool ReviewDiscoveryUpdate(", 1)[1].split("bool ValidateDiscoveries(", 1)[0]
        self.assertIn("Tick>=Fact.UpdatedWorldTick", review)
        self.assertIn("Existing.Category==Discovery.Category", review)
        self.assertIn("Strength(Discovery.BeliefState)>Strength(Fact.BeliefState)", review)
        record = src.split("bool RecordDiscoveries(", 1)[1]
        self.assertIn("if (!bUpdate) continue;", record)
        self.assertIn("Fact.LearnedWorldTick = Learned", record)
        self.assertIn("Fact.SourceEventId = Receipt", record)

    def test_only_effective_substantive_changes_are_in_exact_authorizing_receipt(self):
        src = (ROOT / "OGNarrativeService.cpp").read_text()
        apply = src.split("bool FOGNarrativeService::Apply(", 1)[1]
        self.assertIn("if (bUpdate) EffectiveDiscoveries.Add(Discovery);", apply)
        self.assertIn("DiscoveryFingerprint(Discovery,Source)", apply)
        self.assertLess(apply.index("Store.AppendWorldEvent(Event,Error)"),
                        apply.index("RecordDiscoveries(Store,EffectiveDiscoveries"))
