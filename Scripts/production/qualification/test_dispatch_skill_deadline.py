"""Portable wiring guard for already learned Dispatch capability."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class DispatchSkillDeadlineTests(unittest.TestCase):
    def test_preview_and_due_resolution_use_their_own_canonical_ticks(self):
        authored = (WORLD / "OGDispatchAuthored.cpp").read_text(encoding="utf-8")
        gathering = (WORLD / "OGGatheringDispatch.cpp").read_text(encoding="utf-8")
        qualification = authored.split("bool HasDispatchSkill(", 1)[1].split(
            "TArray<TSharedPtr<FJsonValue>> AuthoredPartyJson", 1)[0]
        self.assertIn("Row.LearnedWorldTick>=0 && Row.LearnedWorldTick<=AsOf", qualification)
        self.assertIn("HasDispatchSkill(Store,Participant,Skill,State,AsOf,", qualification)
        self.assertIn("CheckQualification(Store,Definition,Participants,Tick,", gathering)
        self.assertIn("D.RequiredParticipantSkillState,Tick,Skilled", authored)
        self.assertIn("FName(*SkillState),Order.ResolveWorldTick,Qualified", authored)


if __name__ == "__main__":
    unittest.main()
