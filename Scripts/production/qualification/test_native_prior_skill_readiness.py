"""Portable contract: source readiness requires an actual earlier own skill completion."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NativePriorSkillReadiness(unittest.TestCase):
    def test_exact_done_receipt_not_reaction_cancel_or_visual_is_recorded(self):
        def read(name):
            return (SOURCE / "Private/Combat" / name).read_text()
        turn = read("OGTurnBattle.cpp")
        self.assertIn("!bInterrupt && State.ExecutionMode==EOGCombatExecutionMode::Turn", turn)
        self.assertIn("RecordNativeCompletedSkill(Action,ResolvedSequence,AcceptedVersion)", turn)
        world = read("OGWorldAbilityRuntime.cpp")
        self.assertIn("if (bCompletedCast) RecordNativeCompletedSkill(Root,Sequence,AcceptedVersion)", world)
        self.assertIn("CompleteWorldOwnerAction(Root,Error,true,&Activations,Cast.AcceptedVersion)", world)
        self.assertIn("CompleteWorldOwnerAction(Cast.Root,Error,false,&Activations)", world)
        preflight = read("OGTurnBattleNativeAbilities.cpp")
        self.assertIn("!Continuation && Definition->RequiredEarlierResolvedOwnSkill.IsValid()", preflight)
        self.assertIn("NativeCompletedSkills.Find(Source.UnitEntityId)", preflight)

    def test_proof_survives_compaction_and_has_explicit_codec_version(self):
        codec = (SOURCE / "Private/Combat/OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("NativePriorSkillHistoryVersion=11", codec)
        self.assertIn("F.MapWith(B.NativeCompletedSkills", codec)
        self.assertIn("if (SkillReceipt.Value>=FirstRetainedSequence)", codec)
        self.assertIn("Entry->SourceUnitId!=OwnerHistory.Key", codec)
        self.assertIn("Entry->SkillId!=SkillReceipt.Key", codec)
        self.assertIn("world_action_cancelled_owner_action", codec)


if __name__ == "__main__":
    unittest.main()
