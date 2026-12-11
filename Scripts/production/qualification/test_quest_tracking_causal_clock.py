"""Portable source contract for the persistent quest-guidance preference."""
from pathlib import Path
import unittest

NARRATIVE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative"


class QuestTrackingCausalClock(unittest.TestCase):
    def test_journal_and_updates_use_exact_preference_as_of_world_tick(self):
        src = (NARRATIVE / "OGNarrativeService.cpp").read_text()
        read = src.split("bool FOGNarrativeService::ReadTrackedQuestId(", 1)[1].split("bool FOGNarrativeService::SetTrackedQuest(", 1)[0]
        self.assertIn('if (Payload->HasField(TEXT("updated_world_tick")))', read)
        self.assertIn("LastTick > AsOfWorldTick", read)
        self.assertIn("TickText != LexToString(LastTick)", read)
        self.assertIn("ReadTrackedQuestId(Ruler, Current, Error, Tick)", src)
        self.assertIn('SetStringField(TEXT("updated_world_tick"), LexToString(Tick))', src)
        journal = (NARRATIVE / "OGNarrativeSessionSubsystem.cpp").read_text()
        self.assertIn("ReadTrackedQuestId(Context.RulerId, TrackedQuest, TrackingError, Core->GetCanonicalWorldTick())", journal)

    def test_tracking_new_choice_never_precedes_its_saved_quest_state(self):
        src = (NARRATIVE / "OGNarrativeService.cpp").read_text()
        write = src.split("bool FOGNarrativeService::SetTrackedQuest(", 1)[1].split("bool FOGNarrativeService::RememberReviewedQuestOffer(", 1)[0]
        self.assertLess(write.index("Tick < State.UpdatedWorldTick"), write.index("ReadQuestExpiration"))
        self.assertLess(write.index("ReadTrackedQuestId(Ruler, Current, Error, Tick)"), write.index("Transaction.Commit()"))
