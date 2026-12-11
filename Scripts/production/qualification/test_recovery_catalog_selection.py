"""Ensure an explicit recovery confirmation identifies the same catalog backup and bytes."""
from hashlib import md5
from pathlib import Path
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class RecoveryCatalogSelectionTests(unittest.TestCase):
    def test_append_and_replace_cannot_reuse_confirmed_identity(self):
        with tempfile.TemporaryDirectory() as work:
            prior = Path(work) / "prior.db"
            next_file = Path(work) / "different.db"
            prior.write_bytes(b"first validated history")
            next_file.write_bytes(b"other validated history")
            digest = lambda path: md5(path.read_bytes()).hexdigest()
            selection = ("backup-A", prior, digest(prior))
            catalog = [selection]
            catalog.insert(0, ("backup-B", next_file, digest(next_file)))
            self.assertNotEqual(catalog[0], selection)
            self.assertEqual(next(row for row in catalog if row[0] == selection[0]), selection)
            prior.write_bytes(b"valid but different world occupying the confirmed path")
            self.assertNotEqual(digest(prior), selection[2])

    def test_case_distinct_catalog_ids_have_distinct_shipping_safe_tokens(self):
        identities = ("WorldSnapshot_T", "worldsnapshot_t", "préservation")
        tokens = [value.encode("utf-8").hex() for value in identities]
        self.assertEqual(len(set(tokens)), len(identities))
        for value, token in zip(identities, tokens):
            self.assertEqual(token, token.lower())
            self.assertEqual(bytes.fromhex(token).decode("utf-8"), value)

    def test_confirmation_identity_and_hash_reach_the_real_import_gate(self):
        hud = (SOURCE / "World/OGStartingRegionPresentation.cpp").read_text(encoding="utf-8")
        self.assertIn('TEXT("OG.Recovery.Restore.%s"),', hud)
        token = hud.split("FString BackupCatalogHitBoxToken(", 1)[1].split(
            "bool AreFoundationDebugFixturesEnabled(", 1
        )[0]
        self.assertIn("FTCHARToUTF8 Utf8(*BackupId)", token)
        self.assertIn('TEXT("0123456789abcdef")', token)
        self.assertIn("Token.AppendChar(Hex[Byte >> 4])", token)
        self.assertIn("Token.AppendChar(Hex[Byte & 15])", token)
        handler = hud.split("if (bExport || bRestore)", 1)[1]
        handler = handler.split('if (BoxName == FName(TEXT("OG.Gacha.Pull"))', 1)[0]
        self.assertNotIn("Entries.IsValidIndex", handler)
        for field in ("Id", "Path", "Hash"):
            self.assertIn("PendingBackupRestore" + field, handler)
        self.assertIn("ImportCanonicalWorldBackup(ConfirmedPath, PreservedPath, Error, ConfirmedHash, &bReplacementCommitted)", handler)
        core = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text(encoding="utf-8")
        importer = core.split("::ImportCanonicalWorldBackup(", 1)[1].split("::ClearCanonicalWorld(", 1)[0]
        self.assertIn("&bCanonicalWorldSafeToOpen,\n            ExpectedSourceHash", importer)
        catalog = (SOURCE / "Persistence/OGRecoveryCatalogService.cpp").read_text(encoding="utf-8")
        admit = catalog.split("::ImportWorldBackup(", 1)[1]
        self.assertLess(admit.index("RequestedSourceHash != ExpectedSourceHash"), admit.index("Files.Copy("))
        self.assertLess(admit.index("StagedOriginalHash != RequestedSourceHash"), admit.index("PrepareWorld("))


if __name__ == "__main__":
    unittest.main()
