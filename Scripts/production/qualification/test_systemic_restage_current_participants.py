"""Portable contract: native restaging cannot use stale admitted bodies."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class SystemicRestageCurrentParticipants(unittest.TestCase):
    def test_restage_proves_live_participants_before_touching_presentation(self):
        src = (ROOT / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp").read_text(
            encoding="utf-8"
        )
        restage = src.split("bool FOGSystemicInteractionRuntime::Restage(", 1)[1]
        restage = restage.split("bool FOGSystemicInteractionRuntime::SetSequence(", 1)[0]
        self.assertIn("Store.IsWriteTransactionActive()", restage)
        self.assertLess(restage.index("ValidateParticipantContinuity(Store,Participant,LastWorldTick"),
                        restage.index("SolveStaging("))
        commit = src.split("bool FOGSystemicInteractionRuntime::CommitEvent(", 1)[1]
        self.assertIn("ValidateParticipantContinuity(Store,Participant,Tick", commit)
