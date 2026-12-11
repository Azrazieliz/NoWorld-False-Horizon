"""Portable call-path fixture for the genuine base motion catalog/calibration bank."""
from pathlib import Path
import unittest

ANIM=Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Animation"


class SharedMotionBaseCatalogCustody(unittest.TestCase):
    def test_base_catalog_and_calibration_prove_embedded_files_before_cached_or_raw_reads(self):
        src=(ANIM/"OGSharedReferenceMotion.cpp").read_text()
        registry=src.split("void Ensure(",1)[1].split("FReferenceRegistry& Registry()",1)[0]
        self.assertLess(registry.index("EmbeddedFile(Host,BaseFile,Error)"),registry.index("if (bAttempted"))
        self.assertLess(registry.index("EmbeddedFile(Host,BaseFile,Error)"),registry.index("LoadFileToString("))
        calibration=src.split("CalibrationBasis(FString& Error,",1)[1].split("bool ScaleAxesMatch",1)[0]
        self.assertLess(calibration.index("EmbeddedFile(Host,CalibrationFile,Error)"),calibration.index("if (R.Calibration)"))
        self.assertLess(calibration.index("EmbeddedFile(Host,CalibrationFile,Error)"),calibration.index("LoadFileToString("))

    def test_live_character_motion_supplies_host_at_selection_enumeration_and_rig_binding(self):
        src=(ANIM/"OGSharedMotionControllerComponent.cpp").read_text()
        for marker in ("GetClipIds(GetMotionHost())","Count,Role,GetMotionHost()",
                       "CanonicalId(RequiredSourceClip,GetMotionHost())","Indices,Error,GetMotionHost()"):
            self.assertIn(marker,src)


if __name__=="__main__":
    unittest.main()
