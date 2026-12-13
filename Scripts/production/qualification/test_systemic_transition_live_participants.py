"""Portable contract: contextual transitions cannot adopt unadmitted actors or locations."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class SystemicTransitionLiveParticipants(unittest.TestCase):
    def test_start_rechecks_existing_admission_before_refreshing_it(self):
        src = (ROOT / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp").read_text(
            encoding="utf-8"
        )
        start = src.split("bool FOGSystemicInteractionRuntime::StartNode(", 1)[1]
        start = start.split("bool FOGSystemicInteractionRuntime::SetPacing(", 1)[0]
        self.assertIn("Store.IsWriteTransactionActive()", start)
        continuity = start.index("ValidateParticipantContinuity(Store,Participant,LastWorldTick")
        self.assertLess(continuity, start.index("RefreshCharacters(Error)"))
        self.assertLess(continuity, start.index("SolveStaging("))
        self.assertLess(continuity, start.index("PrepareActionPresentation("))

    def test_explicit_canonical_consequences_can_still_refresh_the_following_node(self):
        src = (ROOT / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp").read_text(
            encoding="utf-8"
        )
        advance = src.split("bool FOGSystemicInteractionRuntime::Advance(", 1)[1]
        committed = advance.split('CommitEvent(FName(TEXT("interaction.action_completed"))', 1)[1]
        self.assertLess(committed.index("RefreshCharacters(Error)"), committed.index("StartNode(Next,Error)"))
        self.assertIn("bCompletionRefreshPending = true;", committed)
        self.assertIn("if (!StartNode(Next,Error)) { Sequence.Insert(Next,0); return false; }", committed)
