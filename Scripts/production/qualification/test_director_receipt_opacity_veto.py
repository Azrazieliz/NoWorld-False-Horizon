"""Portable call-path check for the privacy-only retained native receipt veto."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class DirectorReceiptOpacityVetoTests(unittest.TestCase):
    def test_imported_unbound_metadata_cannot_bypass_a_real_receipt_binding(self):
        manifest=(SOURCE/"World/OGWorldRegionManifest.cpp").read_text()
        visible=manifest.split("::IsPlayerVisible(",1)[1]
        self.assertIn("Host && Host->HasReceiptAuthoredFirstReleaseBinding(Record)",visible)
        self.assertIn("return !bReceiptBound && (bParsed",visible)
        self.assertIn("AuthenticateExternalDeclaration(Record,Error)",visible)
        self.assertIn("HasCommittedFirstRelease(Store,ReleaseId,WorldTick,Error)",visible)
        provider=(SOURCE/"Runtime/OGLocallyInstalledPackageProvider.cpp").read_text()
        query=provider.split("Result.HasReceiptAuthoredFirstReleaseBinding=",1)[1].split("Result.VerifyArtifact",1)[0]
        self.assertIn("ReadReceipt(Root,Native,Authenticated,Raw,Error)",query)
        self.assertIn('Manifest->HasField(TEXT("director_first_release_content_id"))',query)
        self.assertNotIn("Mount",query)
        self.assertNotIn("Register",query)


if __name__ == "__main__":
    unittest.main()
