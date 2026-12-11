"""Portable integration checks; actual native cutoff roundtrip is an unexecuted native fixture."""
from pathlib import Path
import unittest

SRC=Path(__file__).resolve().parents[3] / "Source/OfflineGame"

class PackageUserActivationCutoff(unittest.TestCase):
    def test_explicit_intent_is_committed_with_its_actual_native_transition(self):
        host=(SRC/"Private/Runtime/OGOptionalPackageHost.cpp").read_text()
        acquire=host.split("::AcquireInternal(",1)[1].split("::AcquirePublishedConsumer(",1)[0]
        self.assertLess(acquire.index("ReadUserActivationCutoff(Record.PackageId"),acquire.index("MountContainer(Record.PackageId"))
        self.assertIn("!bExplicitUserRequest || Record.PackageId!=Id",acquire)
        self.assertLess(acquire.index("Manager.ActivateVerifiedPackage(Record"),acquire.index("Manager.SetUserActivationCutoff(Id,false"))
        self.assertLess(acquire.index("Manager.SetUserActivationCutoff(Id,false"),acquire.index("Store.CommitTransaction(Error)"))
        withdraw=host.split("::DeactivateInternal(",1)[1].split("::RetireInactive(",1)[0]
        self.assertLess(withdraw.index("Manager.DeactivateVerifiedClosure(Id,Error)"),withdraw.index("Manager.SetUserActivationCutoff(Id,true"))
        self.assertLess(withdraw.index("Manager.SetUserActivationCutoff(Id,true"),withdraw.index("Store.CommitTransaction(Error)"))
        manager=(SRC/"Private/Runtime/OGPackageManagerService.cpp").read_text()
        self.assertIn("Store.UpsertEntity(UserActivationIntentId(PackageId)",manager)
        self.assertIn("PriorTick>WorldTick",manager)
        self.assertIn('Json->HasTypedField<EJson::Boolean>(TEXT("suppressed"))',manager)
        fixture=(SRC/"Private/Tests/OGOptionalPackageClosureTests.cpp").read_text()
        self.assertIn("Restart and automatic publication cannot reactivate the cutoff",fixture)
        self.assertIn("Explicit parent selection cannot override its dependency's withdrawal",fixture)
        core=(SRC/"Private/Runtime/OGGameCoreSubsystem.cpp").read_text()
        self.assertIn("OptionalPackageHost->AcquireForUser(Id,Lease,Error,GetCanonicalWorldTick())",core)
        self.assertIn("OptionalPackageHost->DeactivateForUser(Id,Error,GetCanonicalWorldTick())",core)
