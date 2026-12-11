"""Private world mutation call sites must remain within their declared native owners."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame"
OWNERS = {
    "UpsertEntitySkill": {"Private/Progression/OGCharacterProgressionService.cpp"},
    "UpsertSkillProvenance": {"Private/Progression/OGCharacterProgressionService.cpp"},
    "UpsertDispatchObjective": {"Private/World/OGDispatchService.cpp"},
    "UpsertDispatchConstraint": {"Private/World/OGDispatchService.cpp"},
    "UpsertEntityTranscendenceState": {"Private/Progression/OGHigherOrderProgressionService.cpp"},
    "UpsertManifestationWorldFantasmState": {"Private/Progression/OGHigherOrderProgressionService.cpp"},
    "UpsertProtagonistWorldManifestationState": {"Private/Progression/OGHigherOrderProgressionService.cpp"},
    "UpsertGrandClassSeat": {"Private/Progression/OGClassRecognitionService.cpp"},
    "DeleteGrandClassSeat": {"Private/Progression/OGClassRecognitionService.cpp"},
    "SetManifestationAnchor": {"Private/World/OGTerritoryControlService.cpp",
                               "Private/Runtime/OGFoundationWorldSimulationRuntime.cpp"},
    "UpsertCharacterConvergenceSource": {"Private/Progression/OGGrandConvergenceService.cpp"},
}


class PrivateWorldMutationOwnershipTests(unittest.TestCase):
    def test_native_call_sites_stay_inside_authorized_services(self):
        pattern = re.compile(r"(?:\.|->)\s*(" + "|".join(OWNERS) + r")\s*\(")
        found = {name: set() for name in OWNERS}
        for path in SOURCE.rglob("*"):
            if path.suffix not in (".h", ".cpp"):
                continue
            for name in pattern.findall(path.read_text(encoding="utf-8-sig", errors="replace")):
                found[name].add(path.relative_to(SOURCE).as_posix())
        self.assertEqual(found, OWNERS)


if __name__ == "__main__":
    unittest.main()
