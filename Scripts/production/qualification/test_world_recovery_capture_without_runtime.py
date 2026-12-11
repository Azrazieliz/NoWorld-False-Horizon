"""Portable call-path checks for recovery capture independent of gameplay readiness."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/Runtime/OGGameCoreSubsystem.cpp"
)


class WorldRecoveryCaptureWithoutRuntime(unittest.TestCase):
    def test_explicit_capture_paths_share_one_settled_preparation_gate(self):
        src = SOURCE.read_text()
        prepare = src.split("::PrepareCanonicalRecoveryCapture(", 1)[1]
        prepare = prepare.split("::CreateManualRecoverySnapshot(", 1)[0]
        self.assertIn("bCanonicalReleaseCallInProgress || bSubmittingNativeAction", prepare)
        self.assertIn("WorldStore->IsWriteTransactionActive()", prepare)
        self.assertIn("if (bCoreReady && !bReleasingCanonicalRuntime", prepare)
        self.assertLess(prepare.index("CheckpointPlayerWorldState("), prepare.index("return WorldStore->Checkpoint(OutError);"))
        snapshot = src.split("::CreateManualRecoverySnapshot(", 1)[1]
        self.assertIn("!PrepareCanonicalRecoveryCapture(OutError)", snapshot.split("::CreateSettledManualRecoverySnapshot(", 1)[0])
        export = src.split("::ExportCanonicalWorldBackup(", 1)[1]
        self.assertLess(export.index("!PrepareCanonicalRecoveryCapture(OutError)"), export.index("ExportWorldBackup("))
