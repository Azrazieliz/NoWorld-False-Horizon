"""Portable contract for recipient-specific native Auto packet previews."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class NativeAutoPacketPreview(unittest.TestCase):
    def test_auto_resolves_each_recipient_via_the_native_magnitude_authority(self):
        cpp = (SOURCE / "OGNativeBattleCommands.cpp").read_text()
        self.assertNotIn("AutoPacketMagnitude(", cpp)
        self.assertLess(cpp.index("Battle.AssessNativeTacticalAction(Expanded,Assessment,Error)"),
                        cpp.index("Ranked.Add({MoveTemp(Expanded),Priority,MoveTemp(Assessment),Key})"))
        assessment = (SOURCE / "OGNativeTacticalAssessment.cpp").read_text()
        self.assertIn("AssessNativeTacticalDefinition(Action,*Definition,Out,Error)", assessment)
        utility = assessment.split("bool FOGTurnBattle::AssessNativeTacticalDefinition", 1)[1]
        self.assertLess(utility.index("for (const auto& Id:Action.TargetUnitIds)"),
                        utility.index("ResolveNativePacketMagnitude(Packet,Attacker,Source,*Target,Defender,TargetRates,Amount,Error,Action.SkillId)"))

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
