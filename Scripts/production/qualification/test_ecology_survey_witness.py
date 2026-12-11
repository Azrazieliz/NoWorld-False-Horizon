"""Portable wiring guard for the native physical-source survey proof."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/World/OGEcologySourceState.cpp"


class EcologySurveyWitnessSourceTests(unittest.TestCase):
    def test_survey_knowledge_checks_committed_event_not_just_fact_id(self):
        reader = SOURCE.read_text(encoding="utf-8").split(
            "bool FOGEcologySourceState::IsKnownTo(", 1
        )[1].split("bool FOGEcologySourceState::Survey(", 1)[0]
        for field in (
            "Store.TryReadWorldEvent(Fact.SourceEventId",
            "Receipt.EventType == SurveyFact",
            "Receipt.PrimaryEntity == Ruler",
            "Receipt.RelatedEntities.Contains(Id)",
            "Receipt.RelatedEntities.Contains(Location)",
            "Receipt.RelatedEntities.Contains(Fact.SourceEntityId)",
            "Receipt.WorldTick == Fact.EvidenceWorldTick",
            "Decode(Receipt.PayloadJson, ReceiptValue)",
        ):
            self.assertIn(field, reader)


if __name__ == "__main__":
    unittest.main()
