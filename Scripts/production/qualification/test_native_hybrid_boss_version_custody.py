"""Portable contract: an authored hybrid transition uses the accepted boss Version."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NativeHybridBossVersionCustody(unittest.TestCase):
    def source(self, path):
        return (SOURCE / path).read_text()

    def test_turn_and_world_capture_at_acceptance_and_bind_completion(self):
        turn = self.source("Combat/OGTurnBattle.cpp")
        body = turn.split("bool FOGTurnBattle::ApplyResolvedActionMutating", 1)[1]
        self.assertLess(body.index("AcceptedVersion=Source->SkillSet.CurrentForm"), body.index("ExecuteNativeAbility("))
        self.assertIn("RecordNativeCompletedSkill(Action,ResolvedSequence,AcceptedVersion)", body)
        world = self.source("Combat/OGWorldAbilityRuntime.cpp")
        accepted = world.split("bool FOGTurnBattle::BeginWorldAbility", 1)[1]
        self.assertLess(accepted.index("Cast.AcceptedVersion=Owner->SkillSet.CurrentForm"),
                        accepted.index("Candidate.SpendNativeAbilityCosts"))
        self.assertIn("CompleteWorldOwnerAction(Root,Error,true,&Activations,Cast.AcceptedVersion)", world)

    def test_save_and_edge_do_not_infer_old_version_from_current_form(self):
        codec = self.source("Combat/OGNativeCombatCheckpoint.cpp")
        self.assertIn("Version>=NativeSkillVersionWitnessVersion", codec)
        self.assertIn("F.Map(B.NativeCompletionVersions)", codec)
        self.assertIn("Entry->AcceptedSkillVersionId", codec)
        self.assertIn("E.AcceptedSkillVersionId!=C.AcceptedVersion", codec)
        runtime = self.source("Runtime/OGGameCoreWorldCombat.cpp")
        self.assertIn("!AcceptedVersion || *AcceptedVersion!=Edge->BossVersionId", runtime)
        recovery = self.source("Runtime/OGGameCoreEncounterRecovery.cpp")
        self.assertIn("CompletedVersion!=Edge->BossVersionId.ToString()", recovery)


if __name__ == "__main__":
    unittest.main()
