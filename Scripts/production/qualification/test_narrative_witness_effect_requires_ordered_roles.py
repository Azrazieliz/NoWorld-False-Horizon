from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative/OGNarrativeKnowledge.cpp"


class NarrativeWitnessEffectRoleTests(unittest.TestCase):
    def test_current_receipt_cannot_fall_back_to_unordered_event_index(self):
        source = SOURCE.read_text()
        proof = source.split("if (!FactId || Schema", 1)[1].split("bool IsCodexCategory", 1)[0]
        self.assertIn('if (Schema == NarrativeCommandReceiptSchema || Witnessed->HasField', proof)
        self.assertIn("SourceWitness == Witness.ToString()", proof)
        self.assertIn("SourceCounterpart == Counterpart.ToString()", proof)
        self.assertIn("if (bVerified || !bRolesMatch", proof)
