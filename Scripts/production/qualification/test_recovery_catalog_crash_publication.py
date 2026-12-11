"""Portable interruption contracts for replacing the single recovery catalog."""
from pathlib import Path
import json
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence/OGRecoveryCatalogService.cpp"


class RecoveryCatalogCrashPublicationTests(unittest.TestCase):
    def test_existing_bytes_are_protected_before_any_active_catalog_replacement(self):
        src = SOURCE.read_text()
        writer = src.split("bool WriteRecoveryCatalogEntries(", 1)[1].split("::LoadEntries(", 1)[0]
        self.assertIn("StoreFlushedCatalogImage(Temporary,PublishedImage,OutError)", writer)
        self.assertLess(writer.index("StoreFlushedCatalogImage(PreviousTemporary,PreviousBytes,OutError)"),
                        writer.index("Files.Move(*CatalogPath, *Temporary"))
        self.assertLess(writer.index("ReadMatchingCatalogBytes(Rollback,PreviousBytes)"),
                        writer.index("Files.Move(*CatalogPath, *Temporary"))
        self.assertLess(writer.index("ReadMatchingCatalogBytes(CatalogPath,PublishedImage)"),
                        writer.index("Files.Delete(*Rollback"))
        self.assertIn("File->Flush(true)", src)

    def test_reader_prefers_active_but_can_use_prior_if_replacement_is_interrupted(self):
        src = SOURCE.read_text()
        with tempfile.TemporaryDirectory() as work:
            folder = Path(work)
            active, previous = folder / "RecoveryCatalog.json", folder / "RecoveryCatalog.json.publication-rollback"
            old = b'{"version":1,"entries":[{"backup_id":"old","path_or_uri":"old.db"}]}'
            active.write_bytes(old)
            if "StoreFlushedCatalogImage(PreviousTemporary,PreviousBytes,OutError)" in src:
                previous.write_bytes(old)
            # Failure model: replacement starts but leaves an invalid active path.
            active.write_bytes(b'{"version":')
            def recover():
                for path in (active, previous):
                    try:
                        return json.loads(path.read_bytes())
                    except (FileNotFoundError, json.JSONDecodeError):
                        pass
                return None
            self.assertEqual(recover(), json.loads(old))
        self.assertLess(src.index("ReadCatalogPublicationImage(CatalogPath"),
                        src.index("ReadCatalogPublicationImage(Rollback"))

    def test_explicit_delete_handles_fallback_before_active_catalog(self):
        src = SOURCE.read_text()
        clear = src.split("::ClearWorld(", 1)[1]
        self.assertLess(clear.index("Files.Delete(*Rollback"), clear.index("Files.Delete(*CatalogPath"))
        self.assertIn("if (bRollbackRetired", clear)
