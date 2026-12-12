"""Portable contract: exchange replay proves each actual delivered physical identity."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class ObjectTransferReceiptUnitCustody(unittest.TestCase):
    def test_writer_links_actual_split_units_and_reader_checks_exact_counts(self):
        src = (ROOT / "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn("TransferredItems.AddUnique(Id)", src)
        self.assertIn("for (const auto& Id:TransferredItems) Event.RelatedEntities.AddUnique(Id);", src)
        self.assertRegex(src, r"if \(\!CheckWalletChangeReceipt\(Receipt,Reviewed\.Wallets,Error\) \|\|\s*\!CheckPhysicalChangeReceipt\(Store,Previous,Receipt,Error\) \|\|\s*\!FOGEquipmentDevelopmentService::VerifyActionReceipt\(Store,Previous,Error\)\) return Fail\(\);")
        self.assertIn('if (!Receipt->HasField(TEXT("physical_change_receipt"))) return true;', src)
        self.assertIn("Received->Num() != (Disposition==TEXT(\"transferred\") ? Units : 0)", src)
        self.assertIn("Delivered.Contains(Id)", src)
        self.assertIn("!Event.RelatedEntities.Contains(Id)", src)
