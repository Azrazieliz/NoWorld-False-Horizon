"""Portable exact queued reaction writer and retained recovery witness contract."""
from pathlib import Path
import json
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class NativeReactionSequenceCustody(unittest.TestCase):
    def test_exact_writer_and_restored_same_owner_rule_sequence(self):
        cpp = (SRC / "OGTurnBattle.cpp").read_text()
        self.assertIn("queue_sequence_exact", cpp)
        self.assertIn("source_sequence_exact", cpp)
        codec = (SRC / "OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("Reaction.QueueSequence>=B.TriggerRuntime.NextQueueSequence", codec)
        self.assertIn("Reaction.SourceSequence>=B.Log.NextSequence", codec)
        self.assertIn("Trigger.TriggerId!=Reaction.TriggerId", codec)
        self.assertIn("Reaction.Action.ActionId!=FOGTurnBattle::NativeReactionActionId", codec)
        self.assertIn("Witness->LogSequence<=Reaction.SourceSequence", codec)

    def test_decimal_string_preserves_exact_distinct_values_past_binary64(self):
        prior, current = (1 << 53), (1 << 53) + 1
        self.assertEqual(float(prior), float(current))
        witness = json.loads(json.dumps({"queue_sequence_exact": str(current), "source_sequence_exact": str(prior)}))
        self.assertEqual(int(witness["queue_sequence_exact"]), current)
        self.assertEqual(int(witness["source_sequence_exact"]), prior)


if __name__ == "__main__":
    unittest.main()
