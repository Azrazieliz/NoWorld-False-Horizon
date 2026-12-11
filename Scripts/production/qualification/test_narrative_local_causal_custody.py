"""Portable contract: contextual narrative needs exact, causal World premises."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative"


class NarrativeLocalCausalCustody(unittest.TestCase):
    def test_shared_service_rejects_future_body_and_location_proof(self):
        src = (ROOT / "OGNarrativeService.cpp").read_text(encoding="utf-8")
        check = src.split("bool ContextCheck(", 1)[1].split("bool AppliesTo(", 1)[0]
        self.assertIn("M.ManifestationId != Interactor", check)
        self.assertIn("M.ManifestationId != C.SubjectId", check)
        self.assertEqual(check.count("M.AcquisitionWorldTick > Tick"), 2)
        self.assertIn("L.LatestGeometryWorldTick > Tick", check)
        self.assertIn("if (!Local) return true;", check)

    def test_physical_adapter_does_not_offer_scene_with_future_geometry(self):
        src = (ROOT / "OGNarrativeSessionSubsystem.cpp").read_text(encoding="utf-8")
        self.assertIn("Location.LatestGeometryWorldTick > Tick", src)
