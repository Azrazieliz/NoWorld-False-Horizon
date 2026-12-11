"""Portable wiring guard for the canonical terminal War custody path."""
import unittest
from pathlib import Path


class TerminalWarCustody(unittest.TestCase):
    def test_terminal_comparison_and_exact_replay_precede_mutations(self):
        root = Path(__file__).resolve().parents[3]
        path = root / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Strategy.cpp"
        writer = path.read_text().split("bool FOGSQLiteWorldStore::UpsertWar(", 1)[1]
        writer = writer.split("bool FOGSQLiteWorldStore::TryReadWar(", 1)[0]
        self.assertIn("bWarFound && Recorded.Status != EOGWarStatus::Active", writer)
        self.assertLess(writer.index("BeginTransaction("), writer.index("TryReadWar("))
        terminal = writer.split("if (bWarFound && Recorded.Status", 1)[1]
        terminal = terminal.split("if (!UpsertEntity(", 1)[0]
        for field in ("FactionId", "SideIndex", "bPrimary", "Status", "StartWorldTick",
                      "EndWorldTick", "ObjectiveType", "ObjectiveTargetEntityId", "ResolutionJson"):
            self.assertIn(field, terminal)
        self.assertIn("return Fail(TEXT(\"A terminal War", terminal)
        self.assertIn("CommitTransaction(OutError)", terminal)
        self.assertIn("return true;", terminal)


if __name__ == "__main__":
    unittest.main()
