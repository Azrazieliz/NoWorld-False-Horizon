"""Portable call-path check for the current accepted receipt during notifications."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NativeCommitProvenancePublication(unittest.TestCase):
    def test_action_and_clock_producers_project_after_commit_before_notify(self):
        branches = [
            ("OGGameCoreSubsystem.cpp", "LastNativeBattleReceipt=ActionEvent.EventId;",
             "SetCommittedNativeCombatProvenance(ActionEvent,AcceptedState,&CompleteAction)", "OnNativeBattleStateCommitted.Broadcast(AcceptedState"),
            ("OGGameCoreRulerTurnCommands.cpp", "LastNativeBattleReceipt = Event.EventId;",
             "SetCommittedNativeCombatProvenance(Event,State,&Action)", "OnNativeBattleStateCommitted.Broadcast(State"),
            ("OGGameCoreWorldCombat.cpp", "LastNativeBattleReceipt=Event.EventId;",
             "SetCommittedNativeCombatProvenance(Event,State,Cause)", "OnNativeBattleStateCommitted.Broadcast(State"),
        ]
        for path, anchor, projection, notify in branches:
            with self.subTest(path=path):
                source = (SOURCE / "Runtime" / path).read_text()
                branch = source.split(anchor, 1)[1]
                self.assertLess(branch.index(projection), branch.index(notify))
                self.assertIn("CommitTransaction(", source.split(anchor, 1)[0][-2000:])

    def test_interaction_requires_matching_persisted_receipt_and_status(self):
        host = (SOURCE / "Interaction/OGFoundationInteractionHost.cpp").read_text()
        self.assertIn("Core->GetLastNativeCombatEventProvenance()", host)
        self.assertIn("TryReadWorldEvent(Event.EventId", host)
        self.assertIn('TryGetNumberField(TEXT("battle_status_after"),Status)', host)

    def test_terminal_opening_projects_its_owned_receipt_before_listeners(self):
        source = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        opening = source.split("LastNativeOpeningReceipt=LastNativeBattleReceipt=OpeningEvent.EventId;", 1)[1]
        notify = opening.index("OnNativeBattleStateCommitted.Broadcast(OpeningState")
        branch = opening[:notify]
        self.assertIn("if (OpeningState.Status==EOGTurnBattleStatus::Completed)", branch)
        self.assertIn("SetCommittedNativeCombatProvenance(OpeningEvent,OpeningState,nullptr)", branch)


if __name__ == "__main__":
    unittest.main()
