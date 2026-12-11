"""Portable call-path fixture; does not execute Unreal or mount a package."""
import pathlib
import unittest

SOURCE = pathlib.Path(__file__).resolve().parents[3] / 'Source/OfflineGame/Private'


class DirectorPackageActivationClosureTests(unittest.TestCase):
    def test_exact_grant_precedes_verification_mount_and_activation_for_every_member(self):
        host = (SOURCE / "Runtime/OGOptionalPackageHost.cpp").read_text()
        acquire = host.split("FOGOptionalPackageHost::Acquire(", 1)[1].split(
            "FOGOptionalPackageHost::AcquirePublishedConsumer", 1)[0]
        loop = acquire.split("for (const FOGContentPackageRecord& Record : Ordered)", 1)[1]
        verified = loop.index("ResolveAndVerify(Record, Container, WorldTick, Error)")
        for mutation in ("MountContainer(", "ActivateVerifiedPackage("):
            self.assertLess(verified, loop.index(mutation))
        resolver = host.split("FOGOptionalPackageHost::ResolveAndVerify(", 1)[1].split(
            "static bool HaveConflictingClaims", 1)[0]
        self.assertIn("Callbacks.HasReceiptAuthoredFirstReleaseBinding(Record)", resolver)
        self.assertLess(resolver.index("Callbacks.ResolveContainer(Record, Container"), resolver.index("HasCommittedFirstRelease("))
        self.assertIn("Store,Container.DirectorFirstReleaseContentId,WorldTick,Error", resolver)
        self.assertLess(resolver.index("HasCommittedFirstRelease("), resolver.index("Callbacks.VerifyArtifact(Record"))
        provider = (SOURCE / "Runtime/OGLocallyInstalledPackageProvider.cpp").read_text().split(
            "FOGLocallyInstalledPackageProvider::Resolve(", 1)[1].split("::Verify(", 1)[0]
        self.assertLess(provider.index("ReadReceipt(Root, Package"), provider.index(
            "FOGWorldRegionManifest::Parse(Package.ManifestJson,Regions,Error,&Container.DirectorFirstReleaseContentId)"))

    def test_existing_live_producers_supply_clock(self):
        core = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        world = (SOURCE / "World/OGPackagedWorldSubsystem.cpp").read_text()
        self.assertIn("Acquire(Package.PackageId,Lease,Failure,RecoveryTick)", core)
        self.assertIn("const int64 RecoveryTick = CanonicalClock ? CanonicalClock->GetCanonicalWorldTick() : -1;", core)
        self.assertIn("AcquireForUser(Id,Lease,Error,GetCanonicalWorldTick())", core)
        host = (SOURCE / "Runtime/OGOptionalPackageHost.cpp").read_text()
        self.assertIn("return AcquireInternal(Id,OutLease,Error,WorldTick,true);", host)
        self.assertIn("OptionalPackageHost->Acquire(Record.PackageId,Lease,Error,Tick)", core)
        self.assertIn("Acquire(Selected.PackageId,NewLease,Error,WorldTick)", world)


if __name__ == '__main__':
    unittest.main()
