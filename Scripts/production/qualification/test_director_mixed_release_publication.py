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
