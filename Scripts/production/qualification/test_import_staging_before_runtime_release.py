"""Portable call-path checks of the canonical import admission boundary."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ImportStagingBeforeRuntimeRelease(unittest.TestCase):
    def test_isolated_copy_validates_before_its_only_canonical_replacement_callback(self):
        src = (SOURCE / "Persistence/OGRecoveryCatalogService.cpp").read_text().split("::ImportWorldBackup(", 1)[1]
        quiesce = src.index("!BeforeCanonicalReplacement(bPreserveUnreadableWorld, OutError)")
        self.assertLess(src.index("StagedStore.RunApplicationValidation("), quiesce)
        self.assertLess(quiesce, src.index("HashFile(SourceBackupPath) != StagedOriginalHash", quiesce))
        self.assertLess(quiesce, src.index("ResolveInterruptedWorldImport(WorldDatabasePath,"))
        self.assertLess(quiesce, src.index("TargetStore.RestoreFrom("))

    def test_rejected_unquiesced_import_cannot_close_then_rebind_world(self):
        src = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text().split("::ImportCanonicalWorldBackup(", 1)[1]
        src = src.split("::ClearCanonicalWorld(", 1)[0]
        self.assertLess(src.index("const auto QuiescePriorWorld"), src.index("!ReleaseCanonicalRuntime("))
        self.assertLess(src.index("WorldStore->Close()"), src.index("bRuntimeQuiesced = true"))
        self.assertIn("ExpectedSourceHash,\n            QuiescePriorWorld)", src)
        self.assertLess(src.index("if (!bRuntimeQuiesced) return false;"), src.index("WorldStore->OpenExisting("))
