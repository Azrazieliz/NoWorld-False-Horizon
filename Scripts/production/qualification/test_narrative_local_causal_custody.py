"""Portable contract: contextual narrative needs exact, causal World premises."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative"


class NarrativeLocalCausalCustody(unittest.TestCase):
    def test_shared_service_rejects_future_body_and_location_proof(self):
        src = (ROOT / "OGNarrativeService.cpp").read_text(encoding="utf-8")
        check = src.split("bool ContextCheck(", 1)[1].split("bool AppliesTo(", 1)[0]
        interactor, subject = check.split("bool SubjectCheck(", 1)
        self.assertIn("CanCommandManifestation(C.RulerId,Interactor,Tick,NAME_None,Commandable,Error)", interactor)
        self.assertIn("M.ManifestationId==Interactor && M.IsLiveLifecycle() && M.AcquisitionWorldTick>=0 && M.AcquisitionWorldTick<=Tick", interactor)
        self.assertIn("M.ManifestationId != C.SubjectId", subject)
        self.assertIn("M.AcquisitionWorldTick > Tick", subject)
        self.assertIn("L.LatestGeometryWorldTick > Tick", check)
        self.assertIn("if (!Local) return true;", check)

    def test_physical_adapter_does_not_offer_scene_with_future_geometry(self):
        src = (ROOT / "OGNarrativeSessionSubsystem.cpp").read_text(encoding="utf-8")
        self.assertIn("Location.LatestGeometryWorldTick > Tick", src)
