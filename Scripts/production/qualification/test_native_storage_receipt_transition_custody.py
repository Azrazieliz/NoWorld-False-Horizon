"""Portable call-path fixture for exact raw native storage recovery transitions."""
from pathlib import Path
import unittest

PROVIDER = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGLocallyInstalledPackageProvider.cpp"


class StorageReceiptTransitionCustody(unittest.TestCase):
    def test_native_move_preserves_the_original_raw_recovery_record(self):
        src = PROVIDER.read_text()
        read = src.split("bool ReadReceipt(",1)[1].split("bool HasNativeReceipt(",1)[0]
        self.assertLess(read.index("RawReceipt=OutRawReceipt?Json"),read.index("Json=SerializeReceipt(Receipt)"))
        self.assertIn("*OutRawReceipt=MoveTemp(RawReceipt)",read)
        move = src.split("::PrepareStorageMove(",1)[1].split("::PublishStorageMove(",1)[0]
        self.assertIn("ReadReceipt(Root, Package, Receipt, Json, Error,&RawReceipt)",move)
        self.assertIn("Move.OriginalJson=MoveTemp(RawReceipt)",move)

    def test_each_storage_transition_checks_the_exact_expected_receipt_before_writing(self):
        src = PROVIDER.read_text()
        for method,before,after in (("PublishStorageMove","OriginalJson","TransitionJson"),
                                    ("FinalizeStorageMove","TransitionJson","DestinationJson"),
                                    ("RollbackStorageMove","TransitionJson","OriginalJson")):
            with self.subTest(method=method):
                body=src.split(f"::{method}(",1)[1].split("\nbool ",1)[0]
                self.assertIn(f"WriteReceiptIfUnchanged(Move.ReceiptFilename,Move.{before},Move.{after},Error)",body)


if __name__ == "__main__":
    unittest.main()
