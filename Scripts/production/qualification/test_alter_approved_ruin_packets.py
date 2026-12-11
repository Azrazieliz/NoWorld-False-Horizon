"""Portable cross-check of Alter's Ruin execution against approved independent source."""
from pathlib import Path
import json
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Combat/OGTurnBattleLuminousAlterV1.cpp"
AUTHORITY = ROOT / "Content/NoWorld/Combat/AuthoritativeDesign/Luminous_Alter_Offensive_Kit_v1_APPROVED_DESIGN.json"


class AlterApprovedRuinPackets(unittest.TestCase):
    def get_ruin(self):
        return SOURCE.read_text().split('else if (bUlt && Branch == TEXT("ruin"))', 1)[1].split(
            "else if(bUlt)", 1)[0]

    def test_exact_three_authored_strikes_without_unapproved_defeat_wave(self):
        authority = subprocess.check_output(
            ["git", "-C", str(ROOT), "show", f"HEAD:{AUTHORITY.relative_to(ROOT).as_posix()}"], text=True)
        plan = next(v for v in json.loads(authority)["ultimate"]["variants"] if v["id"] == "ruin")
        weights = ",".join(str(item) for item in plan["scaling"]["atk_bps_per_target"])
        branch = self.get_ruin()
        self.assertIn(f"RuinBps[]={{{weights}}}", branch)
        self.assertIn("Strike(Id,Power,1800,false,false,&ThisHit)", branch)
        self.assertNotIn("Strike(Id, 30000", branch)
        self.assertNotIn("bAlreadyBleeding", branch)

    def test_primary_defeat_and_wound_require_their_actual_cause(self):
        branch = self.get_ruin()
        self.assertIn("bPrimaryDefeatedByCast|=Id==Primary", branch)
        self.assertLess(branch.index("ThisHit.GetSign()<=0"), branch.index("bPrimaryDefeatedByCast|="))
        self.assertIn("if (bPrimaryDefeatedByCast) Own.RedTithe=FMath::Min(100,Own.RedTithe+10);", branch)
        self.assertIn("bDamaged && Target && Target->IsLivingFieldTarget() && Eligible.Contains(Id)", branch)
        self.assertIn("FMath::Min(2,Own.SeveringWounds.FindRef(Id)+1)", branch)


if __name__ == "__main__":
    unittest.main()
