"""Portable call-path checks of the exact World saved before explicit clear."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ClearWorldFinalSnapshotBoundary(unittest.TestCase):
    def test_exact_fallback_is_after_release_mutations_and_before_canonical_delete(self):
        src = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        clear = src.split("::ClearCanonicalWorld(", 1)[1]
        clear = clear.split("::Deinitialize(", 1)[0]
        self.assertLess(clear.index("CheckpointPlayerWorldState("), clear.index("!ReleaseCanonicalRuntime("))
        self.assertLess(clear.index("!ReleaseCanonicalRuntime("), clear.index("WorldStore->Checkpoint("))
        snapshot = clear.index("!CreateSettledManualRecoverySnapshot(")
        self.assertLess(clear.index("WorldStore->Checkpoint("), snapshot)
        self.assertIn("return false;", clear[snapshot:clear.index("WorldStore->Close()")])
        self.assertLess(snapshot, clear.index("FOGRecoveryCatalogService::ClearWorld("))

    def test_existing_interaction_release_can_write_terminal_authority(self):
        src = (SOURCE / "Interaction/OGFoundationInteractionHost.cpp").read_text()
        release = src.split("::HandleCanonicalRuntimeReleasing()", 1)[1].split("::SetSelectedParticipants", 1)[0]
        cancel = src.split("::Cancel(FName Reason)", 1)[1].split("::TickComponent(", 1)[0]
        self.assertIn('Cancel(TEXT("canonical_world_releasing"))', release)
        self.assertIn("Runtime->Exit(Reason, Tick, Error)", cancel)
