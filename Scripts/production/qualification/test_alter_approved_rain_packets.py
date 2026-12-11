"""Portable cross-check of the optional Alter A2 executor against approved source."""
from pathlib import Path
import json
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Combat"
AUTHORITY = ROOT / "Content/NoWorld/Combat/AuthoritativeDesign/Luminous_Alter_Offensive_Kit_v1_APPROVED_DESIGN.json"


class AlterApprovedRainPackets(unittest.TestCase):
    def test_authored_packet_sequence_and_primary_only_bonus(self):
        def walk(node):
            if isinstance(node, dict):
                if node.get("name") == "Black Eucharist — Rain of Thorns":
                    return node
                for item in node.values():
                    found = walk(item)
                    if found:
                        return found
            elif isinstance(node, list):
                for item in node:
                    found = walk(item)
                    if found:
                        return found
        authority = subprocess.check_output(
            ["git", "-C", str(ROOT), "show", f"HEAD:{AUTHORITY.relative_to(ROOT).as_posix()}"], text=True)
        plan = walk(json.loads(authority))
        self.assertIsNotNone(plan)
        weights = ",".join(str(item) for item in plan["scaling"]["atk_bps_per_target"])
        extra = plan["scaling"]["primary_bonus_atk_bps"]
        cpp = (SOURCE / "OGTurnBattleLuminousAlterV1.cpp").read_text()
        branch = cpp.split("else if (bA2)", 1)[1].split('else if (bUlt && Branch == TEXT("ruin"))', 1)[0]
        self.assertIn(f"NeedleBps[]={{{weights}}}", branch)
        self.assertIn(f"Strike(Id,{extra},SiphonBps", branch)
        self.assertIn("Id==Primary && bPrimarySealedOnActivation", branch)
        self.assertIn("Own.SeveringWounds.FindRef(Id)+1", branch)
        self.assertIn("constexpr int32 SiphonBps=1800;", branch)

    def test_existing_primary_first_all_active_expansion_is_preserved(self):
        hooks = (SOURCE / "OGTurnBattleLuminousHooks.cpp").read_text()
        self.assertIn("All.Insert(Primary,0);", hooks)
        self.assertIn("Expanded.TargetUnitIds=MoveTemp(All);", hooks)


if __name__ == "__main__":
    unittest.main()
