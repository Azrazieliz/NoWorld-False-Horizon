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
        self.assertIn("ReadSkillStateAt(*Row,State,AsOf,Qualified,Error)", qualification)
        self.assertIn("HasDispatchSkill(Store,Participant,Skill,State,AsOf,", qualification)
        self.assertIn("CheckQualification(Store,Definition,Out,Tick,", gathering)
        self.assertIn("D.RequiredParticipantSkillState,Tick,Skilled", authored)
        self.assertIn("const auto& Participants=Quote.ParticipantIds;", authored)
        self.assertIn("ReadIssuedQualification(Store,Order,*Plan,UnavailableParticipants,Order.ResolveWorldTick,", authored)
        self.assertIn("FOGContentId(Skill),FName(*SkillState),Tick,Skilled", authored)
        milestones = (WORLD / "OGDispatchMissionExecution.cpp").read_text(encoding="utf-8")
        self.assertIn("ReadIssuedQualification(Store, Dispatch, *Plan, Unavailable,", milestones)
        self.assertIn("Tick, Qualified, Skilled, Error)", milestones)
        self.assertLess(milestones.index("ReadIssuedQualification(Store, Dispatch,"),
                        milestones.index("TransferMissionResources(Store, *Stage,"))
        self.assertIn("HardConstraints &= Access && TargetExists && Qualified;", milestones)


if __name__ == "__main__":
    unittest.main()
