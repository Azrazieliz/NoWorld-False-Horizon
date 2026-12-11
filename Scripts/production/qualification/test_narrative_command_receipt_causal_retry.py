from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp"


class NarrativeCommandReceiptCausalRetryTests(unittest.TestCase):
    def test_exact_causal_time_and_actors_before_accepting_canonical_retry(self):
        replay = SOURCE.read_text().split("::Apply(", 1)[1].split("FOGNarrativePreview Quote;", 1)[0]
        for invariant in ("Existing.EventId != RequestId", "Existing.WorldTick < 0",
                          "Existing.WorldTick > Tick", "Existing.RelatedEntities.Contains(C.SubjectId)",
                          "Existing.RelatedEntities.Contains(C.InteractorEntityId)"):
            self.assertIn(invariant, replay)
            self.assertLess(replay.index(invariant), replay.index("Already = true"))

    def test_typed_receipt_owns_its_action_and_content(self):
        replay = SOURCE.read_text().split("::Apply(", 1)[1].split("FOGNarrativePreview Quote;", 1)[0]
        for invariant in ("IsNarrativeReceiptSchema(Schema)", "Content != Command.ContentId.Value",
                          "Choice != Command.ChoiceId.Value",
                          "Kind != LexToString(static_cast<int32>(Command.Kind))", "Hash != CommandHash(Command)"):
            self.assertIn(invariant, replay)
