"""Portable call-path evidence for actual engine Pak index equality at publication."""
from pathlib import Path
import unittest

PROVIDER = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGLocallyInstalledPackageProvider.cpp"


class PakMountedIndexCustody(unittest.TestCase):
    def test_published_index_is_the_verified_complete_index(self):
        source = PROVIDER.read_text()
        body = source.split("bool MatchesVerifiedMountedIndex(", 1)[1].split(
            "bool HasIoStoreCompanion(", 1)[0]
        self.assertIn("InspectCompletePakIndex(Pak,Mounted,Error)", body)
        self.assertIn("Mounted.ClaimedObjectPackages!=Verified.ClaimedObjectPackages", body)
        self.assertIn("Mounted.ClaimedFiles.Num()!=Verified.ClaimedFiles.Num()", body)
        self.assertIn("Mounted.ClaimedFiles[Index].Equals(Verified.ClaimedFiles[Index],ESearchCase::CaseSensitive)", body)

    def test_actual_mounted_pak_is_reconciled_before_any_native_load_or_map_publication(self):
        source = PROVIDER.read_text()
        admit = source.split("Result.AdmitContent=", 1)[1].split("Result.WithdrawContent=", 1)[0]
        checked = admit.index("MatchesVerifiedMountedIndex(*(*Entry)->Pak,Container,Error)")
        for consumer in ("ReadCookedNativeReferences(", "if (Paths.IsEmpty())", "Path.TryLoad()"):
            self.assertLess(checked, admit.index(consumer))


if __name__ == "__main__":
    unittest.main()
