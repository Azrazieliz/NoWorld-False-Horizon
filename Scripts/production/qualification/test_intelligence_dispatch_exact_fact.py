"""Portable contract: typed Dispatch reports prove the exact knowledge visible in Intelligence."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class IntelligenceDispatchExactFact(unittest.TestCase):
    def test_typed_dispatch_fact_is_checked_before_projection(self):
        src = (ROOT / "Source/OfflineGame/Private/UI/OGUiViewModelService.cpp").read_text(
            encoding="utf-8"
        )
        evidence = (ROOT / "Source/OfflineGame/Private/World/OGSharedWorldStateService.cpp").read_text()
        self.assertIn('Receipt.EventType != TEXT("dispatch.authored_resolved")', evidence)
        self.assertIn('Report->HasField(TEXT("recorded_fact"))', evidence)
        for marker in ('Receipt.PrimaryEntity != Fact.OwnerEntityId', 'Receipt.WorldTick != Fact.UpdatedWorldTick',
                       'Receipt.RelatedEntities.Contains(Fact.SubjectEntityId)',
                       'Matches(TEXT("key"), Fact.FactKey.ToString())',
                       'Matches(TEXT("source_id"), Fact.SourceEntityId.ToString())',
                       'Matches(TEXT("belief_state"), Fact.BeliefState.ToString())',
                       'Matches(TEXT("value_json"), Fact.ValueJson)',
                       'Confidence == Fact.ConfidenceBps'):
            self.assertIn(marker, evidence)
        view = src.split("bool FOGUiViewModelService::BuildIntelligence(", 1)[1]
        view = view.split("FOGKnowledgeFactViewModel FOGUiViewModelService::ProjectKnowledgeFact", 1)[0]
        self.assertLess(view.index("VerifyProjectedKnowledgeFact(Store,Fact,MAX_int64"),
                        view.index("ProjectKnowledgeFact("))

    def test_legacy_dispatch_receipts_remain_key_bound(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGSharedWorldStateService.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn('Report->TryGetStringField(TEXT("recorded_fact_key"), LegacyKey)', src)
        self.assertIn("LegacyKey == Fact.FactKey.ToString()", src)
