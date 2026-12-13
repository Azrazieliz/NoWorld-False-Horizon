"""Portable contract: a systemic outcome needs its own durable admitted entry."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class SystemicActionRequiresEntryReceipt(unittest.TestCase):
    def test_exact_session_entry_is_proved_before_any_action_effects(self):
        src = (ROOT / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp").read_text(
            encoding="utf-8"
        )
        commit = src.split("bool FOGSystemicInteractionRuntime::CommitEvent(", 1)[1]
        commit = commit.split("void FOGSystemicInteractionRuntime::RestoreGameplay(", 1)[0]
        self.assertIn("Event.EventId = bEntering ? SessionId : SessionEventId(SessionId,SessionJournalSequence+1);", commit)
        for marker in ('Store.TryReadWorldEvent(SessionId, Found, Admission, Error)',
                       'Admission.EventType != TEXT("interaction.entered")',
                       "Admission.PrimaryEntity != RulerId", "Admission.WorldTick > Tick",
                       'AdmittedSession != SessionId.ToString()', 'AdmittedGraph != Graph.GraphId.ToString()'):
            self.assertLess(commit.index(marker), commit.index("Store.AppendWorldEvent(Event, Error)"))
        self.assertIn('Payload->SetStringField(TEXT("entry_event_id"), SessionId.ToString())', commit)
        self.assertLess(commit.index("ValidateSessionFrontier(bEntering,Error)"),commit.index("Store.AppendWorldEvent(Event, Error)"))
        self.assertIn("Admission.EventId != SessionId",commit)
