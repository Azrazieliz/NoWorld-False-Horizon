"""Portable contract: a durable authored request is consumed before its sole attempt."""
from pathlib import Path
import unittest

RUNTIME = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class NativeHybridDurableOneShot(unittest.TestCase):
    def test_sponsors_are_written_atomically_and_recovery_only_reads_explicit_record(self):
        for name, event in (("OGGameCoreSubsystem.cpp", "ActionEvent"), ("OGGameCoreWorldCombat.cpp", "Event")):
            cpp = (RUNTIME / name).read_text()
            self.assertLess(cpp.index(f"AttachAuthoredPhaseRequest(Candidate,FirstSequence,{event}"),
                            cpp.index(f"AppendWorldEvent({event},", cpp.index(f"AttachAuthoredPhaseRequest(Candidate,FirstSequence,{event}")))
        recovery = (RUNTIME / "OGGameCoreEncounterRecovery.cpp").read_text()
        self.assertIn("ReadAuthoredPhaseRequest(*Candidate,Committed,RestoredPhaseRequest,Error)", recovery)

    def test_pre_attempt_claim_commit_and_canonical_duplicate_gate(self):
        cpp = (RUNTIME / "OGGameCoreWorldCombat.cpp").read_text()
        claim = cpp.split("bool UOGGameCoreSubsystem::TryClaimAuthoredPhaseRequest", 1)[1]
        dispatch = claim.split("void UOGGameCoreSubsystem::DispatchCommittedAuthoredPhaseRequest", 1)[1].split(
            "bool UOGGameCoreSubsystem::SetOwnedCombatExecutionMode", 1)[0]
        self.assertIn("TryReadWorldEvent(Claim.EventId,bFound,Previous", claim)
        self.assertLess(claim.index("AppendWorldEvent(Claim,Error)"), claim.index("CommitTransaction(Error)"))
        self.assertLess(dispatch.index("TryClaimAuthoredPhaseRequest"), dispatch.index("SetOwnedCombatExecutionModeInternal"))

    def test_intervening_durable_receipt_refuses_both_claim_and_transition(self):
        cpp = (RUNTIME / "OGGameCoreWorldCombat.cpp").read_text()
        self.assertIn("!VerifyAuthoredPhaseSponsorFrontier(Request,Error)", cpp)
        self.assertIn("Request && !VerifyAuthoredPhaseSponsorFrontier(*Request,E)", cpp)
        recovery = (RUNTIME / "OGGameCoreEncounterRecovery.cpp").read_text()
        gate = recovery.split("bool UOGGameCoreSubsystem::VerifyAuthoredPhaseSponsorFrontier", 1)[1]
        gate = gate.split("bool UOGGameCoreSubsystem::PersistNativeEncounter", 1)[0]
        self.assertIn("IsWriteTransactionActive()", gate)
        self.assertIn('ReadEncounterRecoveryId(*Record,TEXT("receipt_id"),Receipt) || Receipt!=LastNativeBattleReceipt', gate)
        self.assertIn("!IsNativeBoundaryReceiptSuccessor(ActiveCombatRulerId,Request.Battle,Request.Receipt,Receipt,Error)", gate)


if __name__ == "__main__":
    unittest.main()
