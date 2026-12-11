"""Portable source contract for explicit physical survey and canonical map knowledge."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class EcologySurveyLocationKnowledge(unittest.TestCase):
    def test_survey_joins_existing_location_authority_in_one_transaction(self):
        src = (WORLD / "OGEcologySourceState.cpp").read_text().split("bool FOGEcologySourceState::Survey(", 1)[1]
        produce = src.index("Store.AppendWorldEvent(Event, Error)")
        promote = src.index("FOGSharedWorldStateService(Store).RecordLocationDiscovery(Ruler, Location,")
        self.assertLess(produce, promote)
        self.assertIn("EOGLocationKnowledgeLevel::Observed, Tick, Error, Event.EventId", src)
        self.assertLess(promote, src.rindex("Store.CommitTransaction(Error)"))

    def test_shared_location_writer_and_reader_both_verify_exact_survey(self):
        src = (WORLD / "OGSharedWorldStateService.cpp").read_text()
        proof = src.split("bool MatchesLocationDiscoveryReceipt(", 1)[1].split("FName FOGSharedWorldStateService::LocationKnowledgeFactKey", 1)[0]
        self.assertIn('Event.EventType == TEXT("ecology.source_surveyed")', proof)
        self.assertIn('Event.EventType == TEXT("dispatch.authored_resolved")', proof)
        for marker in ('Event.PrimaryEntity == KnowledgeOwner', 'Event.WorldTick == WorldTick',
                       'Event.RelatedEntities.Contains(LocationId)', 'Level == EOGLocationKnowledgeLevel::Observed',
                       'TryGetStringField(TEXT("location_id"), Site) && Site == LocationId.ToString()'):
            self.assertIn(marker, proof)
        self.assertIn("MatchesLocationDiscoveryReceipt(Store, DiscoveryReceiptId", src)
        self.assertIn("MatchesLocationDiscoveryReceipt(Store, Fact.SourceEventId", src)
