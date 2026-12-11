"""Portable causality contract for durable World terminal receipt lineage."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGGameCoreEncounterRecovery.cpp"


class WorldTerminalReceiptLineage(unittest.TestCase):
    def test_terminal_joins_exact_earlier_world_start_not_an_arbitrary_action(self):
        cpp = SOURCE.read_text()
        self.assertIn("Current.EventType==TEXT(\"combat.world_cast_started\")", cpp)
        self.assertIn("UnmatchedTerminals.Find(Cast)", cpp)
        self.assertIn("Expected->Source!=Source", cpp)
        self.assertIn("Expected->Skill!=FOGContentId(SkillText)", cpp)
        self.assertIn("if (!UnmatchedTerminals.IsEmpty()) return Invalid()", cpp)

    def test_uniqueness_and_chronology_are_checked_on_exact_chain_only(self):
        cpp = SOURCE.read_text()
        chain = cpp.split('if (OpeningPayload->HasField(TEXT("combat_receipt_chain_version")))', 1)[1]
        chain, legacy = chain.split("// Old openings have no exact sequence links", 1)
        self.assertIn("!ReadTerminals(Current,*Payload)", chain)
        self.assertIn("TerminalIds.Contains(Cast)", cpp)
        self.assertIn("Sequence<=PreviousSequence", cpp)
        self.assertNotIn("!ReadTerminals", legacy)


if __name__ == "__main__":
    unittest.main()
