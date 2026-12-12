"""Portable integration checks; native package publication fixture is not engine-executed."""
from pathlib import Path
import unittest

SRC=Path(__file__).resolve().parents[3] / "Source/OfflineGame"

class DirectorMixedReleasePublication(unittest.TestCase):
    def test_core_publishes_only_real_released_definition_roots_at_a_committed_boundary(self):
        core=(SRC/"Private/Runtime/OGGameCoreSubsystem.cpp").read_text()
        publish=core.split("::PublishReleasedDefinitionPackages()",1)[1].split("::ActivateInstalledDefinitionPackage(",1)[0]
        for field in ("Store->IsWriteTransactionActive()", "Record.bActivated", "ReleaseId.IsValid()", "Bundles->IsEmpty()",
                      "AuthenticateExternalDeclaration(Record", "HasCommittedFirstRelease(*WorldStore",
                      "ReadUserActivationCutoff(Record.PackageId", "if (Suppressed) continue;",
                      "OptionalPackageHost->Acquire(Record.PackageId"):
            self.assertIn(field,publish)
        self.assertNotIn("AcquireForUser",publish)
        self.assertLess(publish.index("HasCommittedFirstRelease"),publish.index("OptionalPackageHost->Acquire("))
        feed=(SRC/"Private/Runtime/OGGameCoreEventFeed.cpp").read_text()
        self.assertIn('Event.EventType==TEXT("world_director.activated")',feed)
        self.assertIn("bReleasedDefinitionPublicationPending=true",feed)
        self.assertNotIn("PublishReleasedDefinitionPackages()",feed)
        fixture=(SRC/"Private/Tests/OGOptionalPackageClosureTests.cpp").read_text()
        self.assertIn("Mixed definitions and maps share the authenticated release",fixture)
        self.assertIn("A definition-only package may have an exact Director first release",fixture)

    def test_release_publication_precedes_catchup_and_observes_only_committed_due_roots(self):
        core=(SRC/"Private/Runtime/OGGameCoreSubsystem.cpp").read_text()
        boot=core.split("::InitializeCanonicalClock(",1)[1].split("::ConfigureOptionalPackageHost(",1)[0]
        self.assertLess(boot.index("RestoreActivatedDefinitionPackages(OutError)"),boot.index("PublishReleasedDefinitionPackages()"))
        self.assertLess(boot.index("PublishReleasedDefinitionPackages()"),boot.index("CatchupOffline("))
        self.assertLess(boot.index("CanonicalClock->OnCommittedDirectorActivation"),boot.index("CatchupOffline("))
        drain=(SRC/"Private/Runtime/OGCanonicalClockRuntime.cpp").read_text().split("::DrainDueActions(",1)[1].split("::SetLocalTurnBattle(",1)[0]
        tail=drain.split("PendingGameplayDueActions.RemoveAll(",1)[1]
        self.assertLess(tail.index("PersistClockRecord("),tail.index("Store.CommitTransaction(OutError)"))
        self.assertLess(tail.index("Store.CommitTransaction(OutError)"),tail.index("DueActions=MoveTemp(PendingGameplayDueActions)"))
        self.assertLess(tail.index("Store.CommitTransaction(OutError)"),tail.index("OnCommittedDirectorActivation()"))
        self.assertLess(tail.index("return Rollback()"),tail.index("OnCommittedDirectorActivation()"))
        self.assertIn("if (bNewActivation && OnCommittedDirectorActivation)",tail)
        release=core.split("::ReleaseCanonicalRuntime(",1)[1].split("::PumpCanonicalClock(",1)[0]
        self.assertLess(release.index("if (bPublishingReleasedDefinitions)"),release.index("CanonicalClock.Reset()"))
        pump=core.split("::PumpCanonicalClock(",1)[1].split("::FlushCanonicalClockBoundary(",1)[0]
        self.assertLess(pump.index("if (bPublishingReleasedDefinitions)"),pump.index("CanonicalClock->PumpOnline("))
        self.assertLess(pump.index("PublishReleasedDefinitionPackages()"),pump.index("CanonicalClock->CatchupOffline("))
