from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp"


class ObjectWalletReplayAuthorityTests(unittest.TestCase):
    def test_receipt_retry_requires_exact_wallet_proof_before_success(self):
        source = SOURCE.read_text()
        replay = source.split("::ApplyImpl(", 1)[1].split("FOGObjectActionPreview Fresh;", 1)[0]
        self.assertIn("CheckWalletChangeReceipt(Receipt,Reviewed.Wallets,Error)", replay)
        self.assertLess(replay.index("CheckWalletChangeReceipt"), replay.index("AlreadyApplied=true"))

    def test_proof_validates_ordered_owner_resource_and_exact_balances_not_later_state(self):
        source = SOURCE.read_text()
        proof = source.split("bool CheckWalletChangeReceipt(", 1)[1].split("bool CheckPhysicalChangeReceipt", 1)[0]
        for check in ("Rows->Num()!=Reviewed.Num()", "Owner!=Wallet.OwnerId.ToString()",
                      "Resource!=Wallet.ResourceId.ToString()", "Before!=Wallet.Before",
                      "After!=Wallet.After", "HasTypedField<EJson::String>"):
            self.assertIn(check, proof)
        self.assertNotIn("TryReadResourceBalance", proof)
