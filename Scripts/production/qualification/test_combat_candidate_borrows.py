"""Inspect root/callback transaction wiring without starting Unreal."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"

def body(source, name):
    return source.split("FOGTurnBattle::" + name + "(", 1)[1].split(
        "\nbool FOGTurnBattle::", 1)[0]

class CandidateBorrowSourceTests(unittest.TestCase):
    def test_public_vitality_borrows_existing_canonical_candidate_before_fallback_copy(self):
        battle = (SRC / "OGTurnBattle.cpp").read_text()
        for name in ("ApplyDamage", "ApplyHealing", "ChangePresence"):
            with self.subTest(operation=name):
                method = body(battle, name)
                borrow = method.index("if (bCombatMutationCandidate)")
                detached = method.index("FOGTurnBattle Candidate=*this")
                self.assertLess(borrow, method.index("return " + name + "Mutating", borrow))
                self.assertLess(method.index("CanBeginRootCombatMutation"), detached)
                self.assertIn("CandidateScope(Candidate.bCombatMutationCandidate,true)", method[detached:])
    def test_root_entry_refuses_borrowed_state_and_checkpoint_publication(self):
        battle = (SRC / "OGTurnBattle.cpp").read_text()
        for name in ("ApplyResolvedAction", "ResolvePendingReplacements", "CompleteTriggeredAction"):
            with self.subTest(operation=name):
                method = body(battle, name)
                self.assertLess(method.index("CanBeginRootCombatMutation"),
                                method.index("FOGTurnBattle Candidate=*this"))
        checkpoint = (SRC / "OGNativeCombatCheckpoint.cpp").read_text()
        for name in ("ExportNativeCheckpoint", "RestoreNativeCheckpointWithBindings"):
            self.assertIn("if (!CanBeginRootCombatMutation(Error)) return false;", body(checkpoint, name))
        commit = body(battle, "CommitCombatCandidate")
        self.assertLess(commit.index("Candidate.bCombatMutationCandidate=false"),
                        commit.index("*this=MoveTemp(Candidate)"))

if __name__ == "__main__":
    unittest.main()
