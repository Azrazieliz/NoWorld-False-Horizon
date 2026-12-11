"""Portable call-path check for the mounted cooked registry's exact byte proof."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGLocallyInstalledPackageProvider.cpp"


class NativeCookedRegistryExactBufferTests(unittest.TestCase):
    def test_native_registry_loader_parses_the_same_archive_it_hashes(self):
        text = SOURCE.read_text()
        body = text.split("bool LoadVerifiedCookedRegistry(", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("LoadVerifiedCookedRegistry(Filename,ExpectedSha256,Options,State,Error)", text)
        self.assertIn("LoadVerifiedCookedRegistry(BaseFile,Container.BaseRegistrySha256,BaseOptions,BaseRegistry,Error)", text)
        self.assertIn("TArray64<uint8> RegistryBytes", body)
        self.assertEqual(body.count("CreateFileReader(*Filename)"), 1)
        self.assertIn("FMemoryReaderView Snapshot(MakeArrayView(RegistryBytes),true)", body)
        self.assertLess(body.index("HashArchiveSha256(Snapshot"), body.index("Snapshot.Seek(0)"))
        self.assertLess(body.index("Snapshot.Seek(0)"), body.index("State.Load(Snapshot,Options,nullptr)"))
        self.assertNotIn("LoadFromDisk", body)
        self.assertNotIn("HashFileSha256(Filename", body)


if __name__ == "__main__":
    unittest.main()
