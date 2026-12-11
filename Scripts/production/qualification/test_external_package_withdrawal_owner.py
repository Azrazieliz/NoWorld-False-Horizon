"""Portable call-path check for the package's logical/native withdrawal owner."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class ExternalPackageWithdrawalOwnerTests(unittest.TestCase):
    def test_external_active_dependents_cannot_be_invalidated_below_publication(self):
        manager=(SOURCE/"OGPackageManagerService.cpp").read_text()
        register=manager.split("::RegisterPackage(",1)[1].split("::RegisterPackageWithDependencies(",1)[0]
        self.assertLess(register.index("MayInvalidateActivation(Prior,false,OutError)"),register.index("UpsertContentPackageRecord"))
        cascade=manager.split("::DeactivatePackageAndDependents(",1)[1].split("::ActivatePackage(",1)[0]
        self.assertIn("MayInvalidateActivation(Current,bNativeWithdrawal,OutError)",cascade)
        self.assertIn("OutError,bNativeWithdrawal))",cascade)
        verified=manager.split("::DeactivateVerifiedClosure(",1)[1].split("::DeactivatePackage(",1)[0]
        self.assertIn("Store.IsWriteTransactionActive()",verified)
        self.assertIn("DeactivatePackageAndDependents(PackageId,Visited,OutError,true)",verified)
        host=(SOURCE/"OGOptionalPackageHost.cpp").read_text().split("::Deactivate(",1)[1].split("::RetireInactive(",1)[0]
        self.assertIn("Entry->LeaseCount!=0",host)
        self.assertEqual(host.count("Manager.DeactivateVerifiedClosure("),2)
        self.assertLess(host.index("Manager.DeactivateVerifiedClosure("),host.index("Callbacks.WithdrawContent"))
        self.assertLess(host.index("Callbacks.WithdrawContent"),host.index("Store.CommitTransaction"))


if __name__ == "__main__":
    unittest.main()
