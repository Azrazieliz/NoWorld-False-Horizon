"""Portable call-path evidence for the receipt/SQLite native installation handoff."""
from pathlib import Path
import unittest

PROVIDER = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGLocallyInstalledPackageProvider.cpp"


class NativeReceiptCommitCustody(unittest.TestCase):
    def test_receipt_publication_is_inside_writer_callback_and_new_keys_never_replace(self):
        src = PROVIDER.read_text()
        writer = src.split("bool WriteReceipt(", 1)[1].split("bool RequireUniqueWorldLocationClaims(", 1)[0]
        self.assertIn("Files.Move(*Filename, *Temp, bAllowReplace, true)", writer)
        install = src.split("::InstallVerifiedPak(", 1)[1].split("::PrepareStorageMove(", 1)[0]
        custody = install.split("const auto RecheckWorldClaims=", 1)[1].split("RegisterPackageWithDependencies(", 1)[0]
        self.assertIn("CurrentReceiptJson.Equals(OriginalReceiptJson,ESearchCase::CaseSensitive)", custody)
        self.assertIn("WriteReceipt(ReceiptFilename,TransitionReceiptJson,Failure,bRepairExistingReceipt)", custody)
        self.assertIn("if (!bReceiptPublished)", install)

    def test_existing_receipts_are_reconciled_against_exact_observed_text(self):
        src=PROVIDER.read_text()
        restore, install=src.split("::RestoreVerifiedRevision(", 1)[1].split("::InstallVerifiedPak(", 1)
        self.assertIn("CurrentReceipt.VerificationIdentity.Equals(Container.VerificationIdentity,ESearchCase::CaseSensitive)", restore)
        self.assertIn("WriteReceiptIfUnchanged(ReceiptFile(Root,Package),Raw,StableJson,Failure)", restore)
        self.assertIn("WriteReceiptIfUnchanged(ReceiptFilename,TransitionReceiptJson,StableReceiptJson,Failure)", install)


if __name__ == "__main__":
    unittest.main()
