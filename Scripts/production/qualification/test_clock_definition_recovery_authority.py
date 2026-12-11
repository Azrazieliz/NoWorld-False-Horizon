"""Portable wiring contract for loaded-clock bootstrap/package recovery."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGGameCoreSubsystem.cpp"


class ClockDefinitionRecoveryAuthority(unittest.TestCase):
    def test_existing_authentic_package_restore_uses_loaded_recovery_tick(self):
        src = SOURCE.read_text()
        restore = src.split("::RestoreActivatedDefinitionPackages(",1)[1].split(
            "::ActivateInstalledDefinitionPackage(",1)[0]
        self.assertIn("CanonicalClock ? CanonicalClock->GetCanonicalWorldTick() : -1",restore)
        self.assertIn("WorldStore->IsWriteTransactionActive()",restore)
        self.assertIn("!Package.bActivated",restore)
        self.assertIn("bRetryFailedOnly && !PreviousFailures.Contains(Package.PackageId)",restore)
        self.assertIn("OptionalPackageHost->Acquire(Package.PackageId,Lease,Failure,RecoveryTick)",restore)
        self.assertIn("OptionalPackageHost->Release(Lease,Failure)",restore)
        boot = src.split("::InitializeCanonicalClock(",1)[1].split("::ConfigureOptionalPackageHost(",1)[0]
        self.assertLess(boot.index("LoadOrCreate(Policy"),boot.index("RestoreActivatedDefinitionPackages(OutError)"))
        self.assertLess(boot.index("RestoreActivatedDefinitionPackages(OutError)"),boot.index("CatchupOffline("))

    def test_resume_retries_failed_assets_without_reordering_clock_or_releasing_gameplay_gate(self):
        src = SOURCE.read_text()
        resume = src.split("::VerifyCoreAfterResume(",1)[1].split("::HandleApplicationWillDeactivate(",1)[0]
        self.assertIn("bWasBackgrounded && OptionalPackageHost && CanonicalClock",resume)
        self.assertLess(resume.index("RestoreActivatedDefinitionPackages(DefinitionError, true)"),
                        resume.index("PumpCanonicalClock("))
        pump = src.split("::PumpCanonicalClock(",1)[1].split("::FlushCanonicalClockBoundary(",1)[0]
        self.assertLess(pump.index("bCoreReady = CanonicalClock->PumpOnline("),
                        pump.index("if (bCoreReady) BindWorldEventFeed()"))


if __name__ == "__main__":
    unittest.main()
