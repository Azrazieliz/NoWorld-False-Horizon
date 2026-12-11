"""Portable contract for native authored teaching on the actual learner."""
from pathlib import Path
import unittest

NARRATIVE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative"


class NarrativeExactLanguageTeaching(unittest.TestCase):
    def test_authored_floors_do_not_lower_existing_proficiency_or_backdate(self):
        src = (NARRATIVE / "OGNarrativeService.cpp").read_text()
        review = src.split("bool ReviewLanguageTeaching(", 1)[1].split("bool Resources(", 1)[0]
        self.assertIn("Store.ListEntityLanguages(Learner", review)
        self.assertIn("Row.EntityId==Learner", review)
        self.assertIn("Prior->ObservedWorldTick>Tick", review)
        self.assertIn("FMath::Max(BeforeSpoken,Rule.AuthoredSpokenBps)", review)
        self.assertIn("FMath::Max(BeforeWritten,Rule.AuthoredWrittenBps)", review)
        self.assertIn("ReviewLanguageTeaching(Store,C,*Effects,Tick", src)

    def test_actual_transaction_commits_one_witness_with_teaching(self):
        src = (NARRATIVE / "OGNarrativeService.cpp").read_text().split("bool FOGNarrativeService::Apply(", 1)[1]
        self.assertIn('Receipt->SetArrayField(TEXT("language_teaching")', src)
        self.assertIn('State->SetStringField(TEXT("language_teaching_event_id"),RequestId.ToString())', src)
        self.assertLess(src.index("Store.AppendWorldEvent(Event,Error)"), src.index("Store.UpsertEntityLanguage(Teaching"))
        self.assertLess(src.index("Store.UpsertEntityLanguage(Teaching"), src.index("return Transaction.Commit();"))
