"""Portable canonical hybrid admission contract for exact authored phase edges."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class AuthoredHybridPhaseEdge(unittest.TestCase):
    def test_exact_encounter_and_earlier_boss_receipt_gate_both_preview_and_commit(self):
        cpp = (SOURCE / "Private/Runtime/OGGameCoreWorldCombat.cpp").read_text()
        self.assertIn('Library->Resolve(TEXT("encounter"),State.EncounterDefinitionId)', cpp)
        self.assertIn("Unit.IdentityId==Edge->BossIdentityId && Unit.SkillSet.CurrentForm==Edge->BossVersionId", cpp)
        self.assertIn("History->Find(Edge->CompletedSkillId)", cpp)
        self.assertIn("*Receipt<Battle.NativePhaseStartSequence", cpp)
        self.assertIn("ResolveOwnedCombatPhaseEdge(Candidate,PhaseEdgeId,Target,E,&PhaseWitness)", cpp)
        self.assertIn("Candidate.SetExecutionMode(Target,E)", cpp)
        self.assertIn("!ResolveOwnedCombatPhaseEdge(*OwnedLuminousTurnBattle,PhaseEdgeId,Mode,Error)", cpp)

    def test_phase_boundary_and_later_skill_receipts_survive_checkpoint(self):
        clock = (SOURCE / "Private/Combat/OGWorldAbilityRuntime.cpp").read_text()
        turn = (SOURCE / "Private/Combat/OGTurnBattle.cpp").read_text()
        codec = (SOURCE / "Private/Combat/OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("NativePhaseStartSequence=Log.GetNextSequence()", clock)
        self.assertIn("History.Add(Action.SkillId,Sequence)", turn)
        self.assertIn("F.Field(B.NativePhaseStartSequence)", codec)
        self.assertIn("B.NativePhaseStartSequence>B.Log.NextSequence", codec)


if __name__ == "__main__":
    unittest.main()
