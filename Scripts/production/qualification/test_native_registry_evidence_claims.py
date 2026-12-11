"""Portable call-path check for the trusted cooked-registry file claim."""
from pathlib import Path
import sys
import unittest

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/"Scripts/production/content_validation/scripts"))
from cooked_registry_contract import registry_logical_path


class NativeRegistryEvidenceClaimsTests(unittest.TestCase):
    def test_native_install_enforces_the_portable_registry_path_and_single_file_claim(self):
        for path in ("Base.assetregistry.bin", "NoWorld/Packages/Some-Root/Cook.assetregistry.bin",
                     "NoWorld/Packages/Scope/.assetregistry.bin"):
            with self.assertRaises(ValueError):
                registry_logical_path(path)
        self.assertIn("Cook.assetregistry.bin",registry_logical_path("NoWorld/Packages/Scope/Cook.assetregistry.bin"))
        provider=(ROOT/"Source/OfflineGame/Private/Runtime/OGLocallyInstalledPackageProvider.cpp").read_text()
        parse=provider.split("bool ParseCookedRegistry(",1)[1].split("FString ReceiptFile",1)[0]
        self.assertIn('Relative.StartsWith(TEXT("NoWorld/Packages/"),ESearchCase::CaseSensitive)',parse)
        self.assertIn("IsRegistryPathToken(Stem)",parse)
        index=provider.split("bool InspectCompletePakIndex(",1)[1].split("\n}\n",1)[0]
        self.assertIn("CookedRegistryClaims!=1",index)
        self.assertIn("Full.Equals(Container.CookedRegistryFile,ESearchCase::CaseSensitive)",index)
        self.assertNotIn("!Container.CookedRegistryFile.IsEmpty() || CookedRegistryClaims!=1",index)


if __name__ == "__main__":
    unittest.main()
