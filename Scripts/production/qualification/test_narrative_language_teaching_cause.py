from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp"


class NarrativeLanguageTeachingCauseTests(unittest.TestCase):
    def test_claimed_lesson_matches_learner_language_both_channels_and_tick(self):
        proof = SOURCE.read_text().split("bool VerifyLanguageTeachingEvidence(", 1)[1].split("bool Conditions(", 1)[0]
        for invariant in ("if (!State->HasField", "Event.WorldTick!=Language.ObservedWorldTick",
                          "Event.RelatedEntities.Contains(Language.EntityId)", "Learner!=Language.EntityId.ToString()",
                          "Id!=Language.LanguageId", "Spoken==Language.SpokenProficiencyBps",
                          "Written==Language.WrittenProficiencyBps", "MatchingLessons==1"):
            self.assertIn(invariant, proof)

    def test_native_author_condition_and_new_teaching_both_verify_claimed_input(self):
        source = SOURCE.read_text()
        condition, teaching = source.split("bool Conditions(", 1)[1].split("bool ReviewLanguageTeaching(", 1)
        self.assertIn("VerifyLanguageTeachingEvidence(Store,*Proof", condition)
        self.assertIn("StampEvent(Stamp,Lesson)", condition)
        self.assertIn("VerifyLanguageTeachingEvidence(Store,*Prior", teaching.split("bool Resources(", 1)[0])
