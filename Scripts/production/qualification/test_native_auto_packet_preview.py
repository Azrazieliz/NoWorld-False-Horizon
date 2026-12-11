"""Portable contract for recipient-specific native Auto packet previews."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class NativeAutoPacketPreview(unittest.TestCase):
    def test_auto_resolves_each_recipient_via_the_native_magnitude_authority(self):
        cpp = (SOURCE / "OGNativeBattleCommands.cpp").read_text()
        utility = cpp.split("double AutoActionUtility", 1)[1].split("bool MatchesAutoFocus", 1)[0]
        self.assertNotIn("AutoPacketMagnitude(", cpp)
        self.assertLess(utility.index("for (const auto& Id:Action.TargetUnitIds)"),
                        utility.index("Battle.TryPreviewNativePacketMagnitude(Packet,Source,*Target,PerRepeat)"))

    def test_preview_uses_dispatch_magnitude_and_outward_stats_without_execution(self):
        cpp = (SOURCE / "OGTurnBattleNativeAbilities.cpp").read_text()
        preview = cpp.split("bool FOGTurnBattle::TryPreviewNativePacketMagnitude", 1)[1].split(
            "bool FOGTurnBattle::ExecuteNativePacketSlices", 1)[0]
        self.assertIn("ProjectOffensiveStats(*this,Source.UnitEntityId,Attacker)", preview)
        self.assertIn("ResolveNativePacketMagnitude(Packet,Attacker,&Source,Target,Defender,DefenderRates,Amount,Error)", preview)
        for mutation in ("ApplyDamage", "ApplyHealing", "SpendNativeAbilityCosts"):
            self.assertNotIn(mutation, preview)


if __name__ == "__main__":
    unittest.main()
