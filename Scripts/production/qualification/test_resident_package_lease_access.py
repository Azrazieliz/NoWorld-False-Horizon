"""Portable call-path check for lease proof at native access time."""
from pathlib import Path
import unittest

HOST = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGOptionalPackageHost.cpp"


class ResidentLeaseAccess(unittest.TestCase):
    def test_existing_leases_recheck_exact_physical_mount_before_access(self):
        source = HOST.read_text()
        provider = source.split("::ReadLiveLeaseClosure(", 1)[1].split("::DescribeLease(", 1)[0]
        self.assertIn("Callbacks.StillPhysicallyMounted(Id,Filename)", provider)
        self.assertIn("Item->LeaseCount<=0", provider)
        self.assertIn("Out=*Closure", provider)
        for signature in ("ValidateAssetAccess", "ValidateContentFileAccess"):
            with self.subTest(signature=signature):
                use = source.split(f"::{signature}(", 1)[1].split("\nbool ", 1)[0]
                self.assertIn("const FGuid Witness=Lease",use)
                self.assertLess(use.index("ReadLiveLeaseClosure(Witness,Closure,Error)"),
                                use.index(f"Callbacks.{signature}(Closure"))
                self.assertIn("Leases.Contains(Witness)", use)
        description = source.split("::DescribeLease(", 1)[1].split("::Release(", 1)[0]
        self.assertIn("ReadLiveLeaseClosure(Lease,Closure,Error)", description)


if __name__ == "__main__":
    unittest.main()
