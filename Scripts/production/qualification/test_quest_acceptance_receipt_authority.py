"""Portable contract: a typed quest cannot advance from fabricated acceptance."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class QuestAcceptanceReceiptAuthority(unittest.TestCase):
    def test_exact_recorded_acceptance_authorizes_active_quest_state(self):
        src = (ROOT / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text(
            encoding="utf-8"
        )
        load = src.split("bool LoadQuest(", 1)[1].split("bool LoadDialogue(", 1)[0]
        self.assertIn('if (Root->HasField(TEXT("acceptance_event_id")))', load)
        self.assertIn("Store.TryReadWorldEvent(Out.AcceptanceEventId,Found,Receipt,Error)", load)
        for marker in ('Receipt.EventType!=NarrativeReceiptType', "Receipt.PrimaryEntity!=Ruler",
                       "Receipt.WorldTick!=P.StartWorldTick", "Receipt.RelatedEntities.Contains(Out.SubjectId)",
                       "EOGNarrativeCommand::AcceptQuest"):
            self.assertIn(marker, load)

    def test_execution_preserves_one_immutable_acceptance_reference(self):
        src = (ROOT / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn("Command.Kind==EOGNarrativeCommand::AcceptQuest ? RequestId : State.AcceptanceEventId", src)
        self.assertIn('Root->SetStringField(TEXT("acceptance_event_id"),Accepted.ToString())', src)
        self.assertLess(src.index('Root->SetStringField(TEXT("acceptance_event_id"),Accepted.ToString())'),
                        src.index("if (!Store.AppendWorldEvent(Event,Error)) return false;", src.index("bool FOGNarrativeService::Apply(")))
