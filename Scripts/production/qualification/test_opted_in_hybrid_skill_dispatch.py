"""Portable contract: only explicit, fresh and settled hybrid requests dispatch."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class OptedInHybridSkillDispatch(unittest.TestCase):
    def test_explicit_default_off_unique_fresh_completion(self):
        plan = (SOURCE / "Public/Combat/OGNativeEncounterDefinition.h").read_text()
        self.assertIn("bRequestOnNamedSkillCompletion=false", plan)
        runtime = (SOURCE / "Private/Runtime/OGGameCoreWorldCombat.cpp").read_text()
        self.assertIn("if (!Edge.bRequestOnNamedSkillCompletion) continue;", runtime)
        self.assertIn("Witness.BossCompletionSequence<FirstSequence", runtime)
        self.assertIn("if (Out.IsSet()) return false;", runtime)

    def test_committed_sources_queue_and_consumption_does_not_retry(self):
        world = (SOURCE / "Private/Runtime/OGGameCoreWorldCombat.cpp").read_text()
        turn = (SOURCE / "Private/Runtime/OGGameCoreSubsystem.cpp").read_text()
        self.assertLess(world.index("!WorldStore->CommitTransaction(Error)) return Fail();", world.index("FOGNativeBattleOutcome Outcome;")),
                        world.index("QueueCommittedAuthoredPhaseRequest(Event)"))
        branch = turn.split("const bool bCaptureActionSetup=", 1)[1]
        self.assertLess(branch.index("!WorldStore->CommitTransaction(OutError)"), branch.index("QueueCommittedAuthoredPhaseRequest(ActionEvent)"))
        run = world.split("void UOGGameCoreSubsystem::DispatchCommittedAuthoredPhaseRequest", 1)[1].split(
            "bool UOGGameCoreSubsystem::SetOwnedCombatExecutionMode", 1)[0]
        self.assertLess(run.index("PendingAuthoredPhaseRequest.Reset()"), run.index("SetOwnedCombatExecutionModeInternal"))
        self.assertIn("!StillAuthorized(Candidate)", world)
        self.assertIn("IsNativeBoundaryReceiptSuccessor(ActiveCombatRulerId,Request->Battle,Request->Receipt,LastNativeBattleReceipt,Error)", world)

    def test_receipt_distinguishes_opted_in_cause(self):
        journal = (SOURCE / "Private/Combat/OGCombatActionJournal.cpp").read_text()
        recovery = (SOURCE / "Private/Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        self.assertIn('TEXT("requested_by_named_skill_completion")', journal)
        self.assertIn('TEXT("requested_by_named_skill_completion")', recovery)
        self.assertIn("!Edge->bRequestOnNamedSkillCompletion", recovery)


if __name__ == "__main__":
    unittest.main()
