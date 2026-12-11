"""Portable call-path checks of the durable World import intent receipt."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Persistence/OGRecoveryCatalogService.cpp"
)


class ImportIntentExactPublication(unittest.TestCase):
    def test_exact_staged_and_reopened_marker_bytes_required(self):
        src = SOURCE.read_text()
        writer = src.split("bool WriteImportIntent(", 1)[1]
        writer = writer.split("::HasInterruptedWorldImport(", 1)[0].split("bool FOGRecoveryCatalogService", 1)[0]
        self.assertIn("Utf8.Length() > MaxImportIntentBytes", writer)
        self.assertLess(writer.index("File->Flush(true)"), writer.index("!MatchesIntent(Temporary)"))
        self.assertLess(writer.index("!MatchesIntent(Temporary)"), writer.index("Files.Move(*Path"))
        self.assertLess(writer.index("Files.Move(*Path"), writer.index("!MatchesIntent(Path)"))
        self.assertIn("FMemory::Memcmp(Bytes.GetData(), Utf8.Get()", writer)

    def test_uncertain_publication_never_licenses_reopening(self):
        src = SOURCE.read_text()
        arm = src.split("const auto ArmIntent", 1)[1].split("ON_SCOPE_EXIT", 1)[0]
        self.assertIn("(bPendingArmed || HasInterruptedWorldImport(WorldDatabasePath))", arm)
        self.assertIn("*OutCanonicalWorldSafeToOpen = false", arm)
        self.assertIn("return bPendingArmed;", arm)
