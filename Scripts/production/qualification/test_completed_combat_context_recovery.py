"""Portable read-only recovery of a previously committed completed context."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class CompletedCombatContextRecovery(unittest.TestCase):
    def test_only_verified_saved_completed_receipt_is_projected(self):
        cpp = (SOURCE / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        restore = cpp.split("bool UOGGameCoreSubsystem::RestoreOwnedNativeEncounterForReceipt", 1)[1]
        preflight, completed = restore.split('if (State==TEXT("completed"))', 1)
        completed = completed.split('if (State==TEXT("provider_required"))', 1)[0]
        self.assertIn("ReadVerifiedEncounterCheckpointReceipt(*WorldStore,Ruler,BattleId,Receipt", preflight)
        self.assertIn("ReadCanonicalEncounterOpening(*WorldStore,Ruler,BattleId,OpeningId", preflight)
        self.assertIn("if (HasOpeningLink)", completed)
        self.assertIn("!SameAdmission() || Committed.EventId!=Receipt", completed)
        self.assertIn("LastNativeCombatEvent.EventId=Committed.EventId", completed)
        self.assertIn("LastNativeCombatEvent.BattleStatus=EOGTurnBattleStatus::Completed", completed)
        for forbidden in ("LastNativeBattleReceipt=", "PublishNativeAction(", "CommitTransaction(", "Restored=true"):
            self.assertNotIn(forbidden, completed)

    def test_existing_session_and_consumers_use_canonical_context(self):
        session = (SOURCE / "Runtime/OGGate12RulerSessionSubsystem.cpp").read_text()
        self.assertIn("Core->RestoreOwnedNativeEncounter(BoundRulerId", session)
        host = (SOURCE / "Interaction/OGFoundationInteractionHost.cpp").read_text()
        self.assertIn("Event.OwningRulerId==BoundRulerId", host)
        self.assertIn("BoundStore->TryReadWorldEvent(Event.EventId", host)


if __name__ == "__main__":
    unittest.main()
