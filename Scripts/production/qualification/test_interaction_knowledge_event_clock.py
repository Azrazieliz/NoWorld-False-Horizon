"""Portable contract: contextual knowledge learns from the actual committed event."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class InteractionKnowledgeEventClock(unittest.TestCase):
    def test_exact_action_tick_is_evidence_and_first_learning_is_preserved(self):
        src = (ROOT / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp").read_text(
            encoding="utf-8"
        )
        commit = src.split("bool FOGSystemicInteractionRuntime::CommitEvent(", 1)[1]
        effect = commit.split("for (auto Record:Consequences->Knowledge)", 1)[1]
        effect = effect.split("for (const auto& Record : PreparedKnowledge)", 1)[0]
        self.assertIn("Store.TryReadKnowledgeFact(Record.OwnerEntityId,Record.FactKey,Record.SubjectEntityId", effect)
        self.assertIn("Record.LearnedWorldTick=PreviouslyLearned?Previous.LearnedWorldTick:Event.WorldTick;", effect)
        self.assertIn("Record.EvidenceWorldTick=Event.WorldTick;", effect)
        self.assertIn("Record.bHasEvidenceWorldTick=true;", effect)
        self.assertIn("Record.SourceEventId=Event.EventId;", effect)
        self.assertIn("PreparedKnowledge.Add(Record);", effect)
        self.assertLess(commit.index("PreparedKnowledge.Add(Record);"), commit.index("Store.AppendWorldEvent(Event, Error)"))
        self.assertLess(commit.index("Store.AppendWorldEvent(Event, Error)"), commit.index("Store.UpsertKnowledgeFact"))
