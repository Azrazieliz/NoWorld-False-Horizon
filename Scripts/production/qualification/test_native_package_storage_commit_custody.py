"""Portable call-path fixture for exact package selection during relocation."""
from pathlib import Path
import unittest

RUNTIME = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class NativePackageStorageCommitCustody(unittest.TestCase):
    def test_native_authority_transfers_the_verified_snapshot_through_retirement(self):
        src = (RUNTIME / "OGGameCoreSubsystem.cpp").read_text()
        move = src.split("::MoveInstalledPackageStorage(", 1)[1].split("::ReleaseCanonicalRuntime(", 1)[0]
        self.assertIn("ResolveInstalledPackageFile(Id,VerifiedPath,Error,&Record)", move)
        self.assertLess(move.index("RetireInactive(Id,Error)"),move.index("NewUri,Error,&Record"))

    def test_copy_can_only_commit_against_its_actual_source_and_known_outcome(self):
        src = (RUNTIME / "OGPackageManagerService.cpp").read_text().split("::MovePackageStorage(", 1)[1]
        src = src.split("::ValidateDependencyGraph(", 1)[0]
        order=("MatchesStorageSource(*ExpectedSource,Package)", "FileManager.Copy(", "Store.BeginTransaction(",
               "MatchesStorageSource(Package,Current)", "PublishStorageMove(", "Store.UpsertContentPackageRecord(",
               "Store.CommitTransaction(", "FinalizeStorageMove(", "const bool bRemovedOriginal")
        offsets=[src.index(marker) for marker in order]
        self.assertEqual(offsets, sorted(offsets))
        uncertain=src.split("if (!Store.RollbackTransaction(ReceiptError)", 1)[1]
        self.assertIn("both verified storage candidates retained", uncertain.split("RemoveOwnedCopy();", 1)[0])


if __name__ == "__main__":
    unittest.main()
