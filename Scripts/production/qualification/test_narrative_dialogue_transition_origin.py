"""Portable source contract for the persistent NPC conversation node."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text()


class NarrativeDialogueTransitionOrigin(unittest.TestCase):
    def test_exact_conversation_transition_requires_retained_action(self):
        reader = SOURCE.split("bool LoadDialogue(", 1)[1].split("const FOGContentId BranchContent", 1)[0]
        for marker in ('if (Root->HasField(TEXT("transition_event_id")))',
                       'Store.TryReadWorldEvent(TransitionId', 'Receipt.PrimaryEntity!=Context.RulerId',
                       '!Receipt.RelatedEntities.Contains(Subject)', 'Receipt.WorldTick!=P.ResolveWorldTick',
                       'Node!=Out.NodeId.ToString()', 'Terminal!=Out.bCompleted', 'Kind!=StartKind && Kind!=ChoiceKind'):
            self.assertIn(marker, reader)

    def test_actual_dialogue_writes_node_and_transition_atomically(self):
        writer = SOURCE.split("bool FOGNarrativeService::Apply(", 1)[1]
        for marker in ('Root->SetStringField(TEXT("transition_event_id"),RequestId.ToString())',
                       'Receipt->SetStringField(TEXT("dialogue_result_node_id"),Quote.Dialogue.NodeId.ToString())',
                       'Receipt->SetBoolField(TEXT("dialogue_result_terminal"),Quote.Dialogue.bCompleted)'):
            self.assertIn(marker, writer)
            self.assertLess(writer.index(marker), writer.index("Store.AppendWorldEvent(Event"))
