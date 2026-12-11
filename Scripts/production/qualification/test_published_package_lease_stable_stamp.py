"""Portable call-path check for published package read-scope ownership."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGOptionalPackageHost.cpp"


class PublishedPackageLeaseStableStampTests(unittest.TestCase):
    def test_hot_consumer_pins_canonical_snapshot_across_mount_witness(self):
        text = SOURCE.read_text()
        body = text.split("::AcquirePublishedConsumerInternal(", 1)[1].split("::DescribeLease(", 1)[0]
        self.assertIn("Store.TryGetCanonicalReadStamp(OutStamp)", body)
        self.assertIn("Store.TryGetActiveTransactionReadStamp(OutStamp)", body)
        self.assertLess(body.index("TGuardValue<bool> Mutating(bMutatingResidency,true)"),
                        body.index("Callbacks.StillPhysicallyMounted"))
        self.assertLess(body.index("ReadScope(Stamp)"), body.index("BuildClosure"))
        self.assertLess(body.index("Callbacks.StillPhysicallyMounted"), body.index("ReadScope(After)"))
        self.assertLess(body.index("After!=Stamp"), body.index("++Mounted.FindChecked"))
        self.assertNotIn("MountContainer(", body)
        self.assertNotIn("ActivatePackage(", body)


if __name__ == "__main__":
    unittest.main()
