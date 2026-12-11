"""Portable call-path checks for exact Android picked-document restore."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class PickedRecoveryDocumentConfirmation(unittest.TestCase):
    def test_exact_picked_bytes_own_the_confirmation(self):
        canvas = (SOURCE / "World/OGStartingRegionPresentation.cpp").read_text()
        action = canvas.split('if (BoxName == FName(TEXT("OG.Recovery.RestorePickedImport")))', 1)[1]
        action = action.split('const FString ExportPrefix', 1)[0]
        self.assertIn("CandidateHash.IsEmpty()", action)
        self.assertLess(action.index("PendingPickedImportHash != CandidateHash"), action.index("ImportCanonicalWorldBackup("))
        self.assertRegex(action, r"ImportCanonicalWorldBackup\(\s*Candidate,\s*PreservedPath,\s*Error,\s*ConfirmedHash")
        self.assertLess(action.index("PendingPickedImportHash.Reset();", action.index("MoveTemp(PendingPickedImportHash)")),
                        action.index("ImportCanonicalWorldBackup("))
        picker = canvas.split('if (BoxName == FName(TEXT("OG.Recovery.PickImport")))', 1)[1]
        self.assertLess(picker.index("PendingPickedImportHash.Reset()"), picker.index("LaunchImport("))

    def test_recovery_hash_rejects_an_invalid_native_digest(self):
        source = (SOURCE / "Persistence/OGRecoveryCatalogService.cpp").read_text()
        digest = source.split("FOGRecoveryCatalogService::HashFile(", 1)[1].split("ExportWorldBackup(", 1)[0]
        self.assertIn("Hash.IsValid() ? LexToString(Hash) : FString()", digest)
