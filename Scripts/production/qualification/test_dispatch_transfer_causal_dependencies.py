"""Portable guard: read exact wallets only when they can affect real transfer."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class DispatchTransferCausalDependenciesTests(unittest.TestCase):
    def test_bulk_owned_access_and_source_stock_precede_receiving_wallet(self):
        cpp = (WORLD / "OGGatheringDispatch.cpp").read_text()
        bulk = cpp.split("Saved gathering source and receiving owner identify the same resource wallet.", 1)[1]
        source = bulk.index("ReadStock(Store,Order.TargetEntityId")
        destination = bulk.index("ReadStock(Store,Order.OwnerEntityId")
        self.assertLess(bulk.index("if (Access && Owned &&"), source)
        self.assertLess(source, bulk.index("if (Access && Owned && Source>=Plan.Amount &&"))
        self.assertLess(bulk.index("if (Access && Owned && Source>=Plan.Amount &&"), destination)
        self.assertIn("Wallet,Failure, Tick", bulk)
        self.assertLess(destination, bulk.index("Store.SetResourceBalance("))

    def test_support_shortage_does_not_need_destination_history(self):
        cpp = (WORLD / "OGDispatchAuthored.cpp").read_text()
        transfer = cpp.split("if (bSuccess && bTransfer)", 1)[1].split("if (bSuccess && bReveal)", 1)[0]
        source = transfer.index("TryReadResourceBalance(Origin")
        destination = transfer.index("TryReadResourceBalance(Target")
        self.assertLess(source, transfer.index("if (bSourceFound && Stock >= Amount &&"))
        self.assertLess(transfer.index("if (bSourceFound && Stock >= Amount &&"), destination)
        self.assertIn("Destination,Error, Tick", transfer)
        self.assertLess(destination, transfer.index("SetResourceBalance(Origin"))


if __name__ == "__main__":
    unittest.main()
