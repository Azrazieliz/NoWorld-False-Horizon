"""Portable source wiring guard for the native discovery chronology and reader."""
from pathlib import Path
import unittest

STORE = (Path(__file__).resolve().parents[3] /
         "Source/OfflineGame/Private/World/OGSharedWorldStateService.cpp")


class LocationDiscoveryAuthorityTests(unittest.TestCase):
    def setUp(self):
        self.text = STORE.read_text(encoding="utf-8")

    def test_discovery_ignores_no_upgrade_and_checks_promotion_tick_before_mutation(self):
        writer = self.text.split("::RecordLocationDiscovery(", 1)[1].split(
            "::TryReadLocationKnowledge(", 1)[0]
        self.assertIn("WorldTick < 0 || !IsDiscoveryLevel(Level)", writer)
        self.assertLess(writer.index("if (Level <= PriorLevel) return true;"),
                        writer.index("if (WorldTick < Existing.UpdatedWorldTick)"))
        self.assertLess(writer.index("if (WorldTick < Existing.UpdatedWorldTick)"),
                        writer.index("Store.UpsertKnowledgeFact("))

    def test_reader_and_writer_share_integer_parser_not_rounding(self):
        writer = self.text.split("::RecordLocationDiscovery(", 1)[1].split(
            "::TryReadLocationKnowledge(", 1)[0]
        reader = self.text.split("::TryReadLocationKnowledge(", 1)[1].split(
            "::UpdatePhysicalPresence(", 1)[0]
        self.assertNotIn("RoundToInt", writer + reader)
        self.assertIn("(*Value)->Type != EJson::Number", self.text)
        self.assertIn("Number != static_cast<int32>(Number)", self.text)
        self.assertIn("ParseDiscoveryLevel(Existing, PriorLevel, OutError)", writer)
        self.assertLess(reader.index("ParseDiscoveryLevel(Fact, Level, OutError)"),
                        reader.index("OutLevel = Level;"))


if __name__ == "__main__":
    unittest.main()
