"""Portable check joining physical survey, authored source and World knowledge."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class EcologySurveyInstalledOwnerTests(unittest.TestCase):
    def test_only_named_native_input_can_publish_installed_survey(self):
        header = (SRC / "OGEcologySourceState.h").read_text()
        private = header.split("private:", 1)[1]
        self.assertIn("friend class UOGEcologyHarvestComponent;", private)
        self.assertIn("const UOGEcologyHarvestDefinition& Definition", private)
        self.assertIn("#if WITH_DEV_AUTOMATION_TESTS\n    friend class FOGEcologySourceTransactionTest;", private)
        writer = (SRC / "OGEcologySourceState.cpp").read_text().split("bool FOGEcologySourceState::Survey(", 1)[1]
        target = writer.index("WriteObservedSurvey(Store")
        for marker in ("Library->Resolve(", "Definition.ValidateDefinition(Error)",
                       "Definition.ReadExactSite(Store,OriginalId,Tick,"):
            self.assertLess(writer.index(marker), target)
        self.assertIn("Definition.DefinitionId, Ruler, Observer, Tick, Error", writer)

    def test_native_survey_join_follows_admitted_contact_and_local_owner(self):
        cpp = (SRC / "OGEcologyHarvest.cpp").read_text()
        direct = cpp.split("bool UOGEcologyHarvestComponent::TryHarvest(", 1)[1]
        survey = direct.index("FOGEcologySourceState::Survey(Store, Source, *Definition")
        self.assertLess(direct.index("ResolveEcologyHit(Hit, Source"), survey)
        self.assertLess(direct.index("ResolveWorldAuthority(Ruler, Unit"), survey)
        self.assertLess(direct.index("if (!bKnown)"), survey)


if __name__ == "__main__":
    unittest.main()
