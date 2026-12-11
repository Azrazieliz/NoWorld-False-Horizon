"""Portable call-path fixture for existing embedded visual and appearance content."""
from pathlib import Path
import re
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class EmbeddedCharacterCompatibilityCustody(unittest.TestCase):
    def test_native_base_loads_validate_raw_compatibility_authority_before_reading(self):
        visual=(SOURCE/"UI/OGGate12CharacterVisualCatalog.cpp").read_text()
        read=visual.split(" ReadExactRow(",1)[1].split("void ApplyAppearance(",1)[0]
        self.assertLess(read.index("Lease->ValidateContentFile(File,false,Error)"),read.index("LoadFileToString("))
        legacy=visual.split("bool ApplyLegacyVisual(",1)[1].split("::GetRuntimeCatalog(",1)[0]
        self.assertLess(legacy.index("Lease->ValidateContentFile(File,false,Error)"),legacy.index("ImportFileAsTexture2D("))
        appearance=(SOURCE/"Characters/OGCharacterAppearanceComponent.cpp").read_text()
        self.assertIn("Legacy->ValidateContentFile(Registry,false,Error)",appearance)

    def test_real_callers_supply_native_host_and_factory_object_cannot_borrow_optional_content(self):
        visual=(SOURCE/"UI/OGGate12CharacterVisualCatalog.cpp").read_text().split("::FindExact(",1)[1]
        factory=visual.split("noworld.content_factory.index.v1",1)[1]
        self.assertLess(factory.index("ForBase(Host,FSoftObjectPath(Asset),Error)"),
                        factory.index("LoadObject<UOGCharacterAppearanceDefinition>"))
        for file in ("OGGate12NativeRulerWidget.cpp","OGGate12NativeRulerGacha.cpp","OGGate12NativeRulerFormation.cpp"):
            src=(SOURCE/"UI"/file).read_text()
            calls=re.findall(r"->FindExact\(([^()]+),\s*(GetVisualPackageHost\(\))?\)", src)
            self.assertEqual(len(calls),src.count("->FindExact("))
            self.assertTrue(all(host=="GetVisualPackageHost()" for _,host in calls))
        world=(SOURCE/"World/OGStartingRegionPresentation.cpp").read_text()
        self.assertIn("FindExact(Pool.IdentityId,Pool.VersionId,Host)",world)
        ruler=(SOURCE/"Runtime/OGGate12RulerSessionSubsystem.cpp").read_text()
        self.assertIn("FindExact(IdentityId, Record.ActiveVersionId,Core->GetOptionalPackageHost())",ruler)


if __name__ == "__main__":
    unittest.main()
