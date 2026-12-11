"""Portable call-path evidence for the compatibility asset loader's existing clock."""
from pathlib import Path
import unittest

RUNTIME = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class DirectorIndirectAssetClock(unittest.TestCase):
    def test_host_can_use_live_canonical_clock_for_existing_indirect_caller(self):
        old_loader = (RUNTIME / "OGOptionalAssetRuntime.cpp").read_text()
        self.assertIn("EnsureMounted(Ref.PackageId, ContainerLease, Reason)", old_loader)
        core = (RUNTIME / "OGGameCoreSubsystem.cpp").read_text()
        self.assertEqual(core.count("[this] { return GetCanonicalWorldTick(); }"), 2)
        host = (RUNTIME / "OGOptionalPackageHost.cpp").read_text().split("::ResolveAndVerify(", 1)[1]
        resolve = host.index("Callbacks.ResolveContainer(Record, Container, Error)")
        release = host.index("HasCommittedFirstRelease(")
        self.assertLess(resolve, host.index("Container.DirectorFirstReleaseContentId.IsValid()", resolve))
        self.assertLess(host.index("WorldTick=ReadCanonicalWorldTick()", resolve), release)
        self.assertIn("if (WorldTick<0 && ReadCanonicalWorldTick", host[resolve:release])


if __name__ == "__main__":
    unittest.main()
