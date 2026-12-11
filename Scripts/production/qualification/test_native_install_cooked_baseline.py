"""Portable call-path check for the cooked target attached to native install."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGLocallyInstalledPackageProvider.cpp"


class NativeInstallCookedBaselineTests(unittest.TestCase):
    def test_incompatible_declared_base_never_becomes_the_current_installed_revision(self):
        text = SOURCE.read_text()
        helper = text.split("bool VerifyDeclaredCookedCompatibility(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (Evidence.CookedRegistryFile.IsEmpty()) return true;", helper)
        self.assertIn("HashFileSha256(BasePath,Actual,Error)", helper)
        self.assertIn("Evidence.BaseRegistrySha256", helper)
        select, install = text.split("::RestoreVerifiedRevision(", 1)[1].split("::InstallVerifiedPak(", 1)
        self.assertLess(select.index("VerifyDeclaredCookedCompatibility"), select.index("RegisterPackageWithDependencies"))
        self.assertLess(install.index("VerifyDeclaredCookedCompatibility"), install.index("Files.Copy"))
        self.assertIn("const FString BaseFile=BaseCookedRegistryPath();", text)
        self.assertIn('FPaths::ProjectDir()/TEXT("AssetRegistry.bin")', text)


if __name__ == "__main__":
    unittest.main()
