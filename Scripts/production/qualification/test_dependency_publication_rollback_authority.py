"""Portable rollback call-path guard; no Unreal or native provider execution."""
from pathlib import Path
import unittest

HOST = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGOptionalPackageHost.cpp"


class RollbackAuthority(unittest.TestCase):
    def test_failed_sqlite_rollback_cannot_republish_native_definitions(self):
        deactivate = HOST.read_text().split("::Deactivate(", 1)[1].split("::RetireInactive(", 1)[0]
        rollback = deactivate.split("if (!Store.RollbackTransaction(Failure)", 1)[1]
        self.assertIn("return false;", rollback.split("RestorePublication(Withdrawn[I]", 1)[0])

    def test_restore_keeps_exact_active_snapshot_and_dependency_publication(self):
        restore = HOST.read_text().split("::RestorePublication(", 1)[1].split("::Deactivate(", 1)[0]
        guard = restore.split("const auto CanRestore=", 1)[1].split("Callbacks.AdmitContent(Entry->Record", 1)[0]
        for field in ("Current.bActivated", "Current.Version", "Current.ContentHash",
                      "Current.ManifestJson", "Current.InstallUri", "Store.ListPackageDependencies("):
            self.assertIn(field, guard)
        self.assertIn("!CanRestore(Id,*Entry)", guard)
        self.assertIn("!CanRestore(Current,*Dep)", guard)
        self.assertIn("!Dep->bContentAdmitted", guard)


if __name__ == "__main__":
    unittest.main()
