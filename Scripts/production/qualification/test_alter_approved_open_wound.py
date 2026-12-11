"""Portable original-authority scope for Alter Open Wound."""
from pathlib import Path
import json
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Combat/OGTurnBattleLuminousAlterV1.cpp"
AUTHORITY = ROOT / "Content/NoWorld/Combat/AuthoritativeDesign"


class AlterApprovedOpenWound(unittest.TestCase):
    def test_retained_approved_v1_not_pending_v4_ultimate_multiplier(self):
        plan = json.loads(subprocess.check_output(
            ["git", "-C", str(ROOT), "show", "HEAD:" + (AUTHORITY / "Luminous_Alter_Offensive_Kit_v1_APPROVED_DESIGN.json").relative_to(ROOT).as_posix()], text=True))
        proposal = json.loads(subprocess.check_output(
            ["git", "-C", str(ROOT), "show", "HEAD:" + (AUTHORITY / "Gate04_Luminous_FiveForms_Combat_v4_ORIGINAL_APPROVED.json").relative_to(ROOT).as_posix()], text=True))
        self.assertIn("Approved v1 retained", proposal["approval"]["Alter"])
        self.assertIn("+14% Alter-owned sword damage", json.dumps(plan))
        strike = SOURCE.read_text().split("auto Strike=", 1)[1]
        self.assertIn('const bool bAuthoredSwordBranch=bA1 || (bUlt && Branch==TEXT("harvest"));', strike)
        self.assertIn("bAuthoredSwordBranch && Own.SeveringWounds.FindRef(Id)>=2", strike)
        self.assertIn("Own.WoundExpiryOwnerAction.FindRef(Id)>=Current", strike)
        self.assertIn("Req.AdditionalMultiplierBps.Add(11400)", strike)
        self.assertNotIn("Req.AdditionalMultiplierBps.Add(13000)", strike)


if __name__ == "__main__":
    unittest.main()
