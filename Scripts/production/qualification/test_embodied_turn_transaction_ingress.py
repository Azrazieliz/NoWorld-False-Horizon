"""Portable checks of embodied Turn canonical transaction custody."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"

class EmbodiedTurnTransactionIngressTests(unittest.TestCase):
    def test_public_compatibility_cannot_authorize_embodied_turn(self):
        src = (SRC / "Private/Runtime/OGGameCoreSubsystem.cpp").read_text()
        wrapper = src.split("UOGGameCoreSubsystem::ApplyOwnedLuminousTurnAction(", 1)[1]
        self.assertIn("ApplyOwnedTurnActionTransaction(Action,nullptr,OutError)", wrapper)
        body = wrapper.split("UOGGameCoreSubsystem::ApplyOwnedTurnActionTransaction(", 1)[1]
        self.assertIn("if (SourceBody || bWorldPresentation || Contact)", body)
        self.assertIn("Contact->GetOwner()!=SourceBody", body)
        self.assertIn("Contact->OwnsResolvedPhysicalSettlement", body)
        self.assertLess(body.index("Contact->OwnsResolvedPhysicalSettlement"),
                        body.index("WorldStore->BeginTransaction"))
        header = (SRC / "Public/Runtime/OGGameCoreSubsystem.h").read_text()
        self.assertIn("ApplyOwnedTurnActionTransaction", header.split("private:", 1)[1])

    def test_contact_witness_is_stack_scoped_and_target_set_stays_exact(self):
        component = (SRC / "Private/Combat/OGTurnContactActionComponent.cpp").read_text()
        self.assertLess(component.index("SettlementWitness(ResolvedPhysicalSettlement,&Expanded)"),
                        component.index("ApplyOwnedTurnActionTransaction(Expanded,this"))
        header = (SRC / "Public/Combat/OGTurnContactActionComponent.h").read_text()
        self.assertIn("ResolvedPhysicalSettlement==&Action", header)
        self.assertIn("bStaged && bResolving && !bStagedRulerCommand", header)
        src = (SRC / "Private/Runtime/OGGameCoreSubsystem.cpp").read_text()
        body = src.split("UOGGameCoreSubsystem::ApplyOwnedTurnActionTransaction(", 1)[1]
        self.assertLess(body.index("CompleteAction.TargetUnitIds!=Action.TargetUnitIds"),
                        body.index("Candidate.ApplyResolvedAction(CompleteAction,OutError,Contact!=nullptr)"))
        battle = (SRC / "Private/Combat/OGTurnBattle.cpp").read_text()
        execute = battle.split("FOGTurnBattle::ApplyResolvedAction(", 1)[1]
        self.assertLess(execute.index("bRequireExactTargets && CompleteAction.TargetUnitIds!=Action.TargetUnitIds"),
                        execute.index("Candidate.ApplyResolvedActionMutating"))

if __name__ == "__main__":
    unittest.main()
