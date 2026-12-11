"""Portable source checks for late-provider recovery of the original owned checkpoint."""
from pathlib import Path
import unittest

RUNTIME = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class NativeRecoveryProviderRetryTests(unittest.TestCase):
    def test_only_a_proven_checkpoint_missing_its_provider_becomes_pending(self):
        source = (RUNTIME / "OGGameCoreEncounterRecovery.cpp").read_text()
        restore = source.split("::RestoreOwnedNativeEncounterForReceipt(", 1)[1]
        pending = restore.index("PendingNativeRecoveryRetry={Ruler,Receipt,Provider,ProviderVersion}")
        self.assertLess(restore.index("ReadVerifiedEncounterCheckpointReceipt"), pending)
        self.assertLess(restore.index("ExpectedReceipt!=Receipt"), pending)
        self.assertLess(restore.index("if (!Registered ||", restore.index("const FName Provider")), pending)
        self.assertNotIn("PendingNativeRecoveryRuler=Ruler", restore)

    def test_unrelated_or_wrong_version_install_never_retries_another_owner_or_checkpoint(self):
        source = (RUNTIME / "OGGameCoreRecoveryProviders.cpp").read_text()
        register = source.split("::RegisterCombatRecoveryProvider(", 1)[1].split("::UnregisterCombatRecoveryProvider(", 1)[0]
        retry = register.index("RestoreOwnedNativeEncounterForReceipt")
        for authority in ("Retry.Provider==Id", "Retry.Version>=Minimum", "Retry.Version<=Maximum",
                          "Session->IsBoundToStoredRuler()", "Session->BoundRulerId==Retry.Ruler"):
            self.assertLess(register.index(authority), retry)
        self.assertIn("Retry.Ruler,Retry.Receipt", register[retry:])
