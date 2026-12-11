"""Portable contract: a durable NPC memory receipt witnesses actual ordered roles."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative"


class NarrativeWitnessExactRoles(unittest.TestCase):
    def test_receipt_attests_only_actual_changed_facts_and_preserves_role_direction(self):
        src = (ROOT / "OGNarrativeService.cpp").read_text(encoding="utf-8")
        self.assertIn("if (bAlreadyKnown && OldValue == Fact.ValueId) continue;", src)
        self.assertIn('Witnessed->SetStringField(TEXT("witness_id"),C.SubjectId.ToString())', src)
        self.assertIn('Witnessed->SetStringField(TEXT("counterpart_id"),Counterpart.ToString())', src)
        self.assertIn("RecordWitnessedFacts(Store,C,ChangedWitnessedFacts", src)

    def test_retained_typed_receipt_cannot_be_substituted_for_reverse_roles(self):
        src = (ROOT / "OGNarrativeKnowledge.cpp").read_text(encoding="utf-8")
        self.assertIn('Schema == NarrativeCommandReceiptSchema || Witnessed->HasField(TEXT("witness_id")) || Witnessed->HasField(TEXT("counterpart_id"))', " ".join(src.split()))
        for marker in ('Witnessed->TryGetStringField(TEXT("witness_id"),SourceWitness) &&',
                       'Witnessed->TryGetStringField(TEXT("counterpart_id"),SourceCounterpart) &&',
                       "SourceWitness == Witness.ToString()", "SourceCounterpart == Counterpart.ToString()",
                       "!bRolesMatch"):
            self.assertIn(marker, src)
