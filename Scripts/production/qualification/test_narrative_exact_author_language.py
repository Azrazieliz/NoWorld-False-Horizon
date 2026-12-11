"""Portable contract for optional authored language conditions on real dialogue."""
from pathlib import Path
import unittest

NARRATIVE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative"


class NarrativeExactAuthorLanguage(unittest.TestCase):
    def test_exact_interactor_and_channel_are_causal(self):
        src = (NARRATIVE / "OGNarrativeService.cpp").read_text()
        review = src.split("bool Conditions(", 1)[1].split("bool Resources(", 1)[0]
        self.assertIn("Store.ListEntityLanguages(Interactor", review)
        self.assertIn("Language.EntityId==Interactor", review)
        self.assertIn("Proof->bHasObservedWorldTick", review)
        self.assertIn("Proof->ObservedWorldTick<=Tick", review)
        self.assertIn("Need.bWritten ? Proof->WrittenProficiencyBps : Proof->SpokenProficiencyBps", review)
        self.assertIn("Proficiency<Need.MinimumProficiencyBps", review)

    def test_requires_an_explicit_authored_condition_only(self):
        src = (NARRATIVE / "OGNarrativeCatalog.cpp").read_text()
        self.assertIn('TEXT("minimum_proficiency_bps"),Language.MinimumProficiencyBps', src)
        self.assertIn('Channel!=TEXT("spoken") && Channel!=TEXT("written")', src)
        fp = (NARRATIVE / "OGNarrativeFingerprint.cpp").read_text()
        self.assertIn("if (!C.RequiredLanguages.IsEmpty())", fp)
