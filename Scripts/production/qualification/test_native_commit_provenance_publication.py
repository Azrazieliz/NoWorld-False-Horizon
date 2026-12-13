"""Portable call-path check for the current accepted receipt during notifications."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NativeCommitProvenancePublication(unittest.TestCase):
    def test_action_and_clock_producers_project_after_commit_before_notify(self):
        branches = [
            ("OGGameCoreSubsystem.cpp", "LastNativeBattleReceipt=ActionEvent.EventId;",
             "SetCommittedNativeCombatProvenance(ActionEvent,AcceptedState,&CompleteAction)", "QueueNativeCombatPublication(ActionEvent,"),
            ("OGGameCoreRulerTurnCommands.cpp", "LastNativeBattleReceipt = Event.EventId;",
             "SetCommittedNativeCombatProvenance(Event,State,&Action)", "QueueNativeCombatPublication(Event,"),
            ("OGGameCoreWorldCombat.cpp", "LastNativeBattleReceipt=Event.EventId;",
             "SetCommittedNativeCombatProvenance(Event,State,Cause)", "QueueNativeCombatPublication(Event,"),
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
        notify = opening.index("QueueNativeCombatPublication(OpeningEvent,")
        branch = opening[:notify]
        self.assertIn("if (OpeningState.Status==EOGTurnBattleStatus::Completed)", branch)
        self.assertIn("SetCommittedNativeCombatProvenance(OpeningEvent,OpeningState,nullptr)", branch)
        handoff = (SOURCE / "Runtime/OGGameCoreCombatHandoff.cpp").read_text()
        queue, publish = handoff.split("bool UOGGameCoreSubsystem::CompletePendingNativeCombatHandoff", 1)
        self.assertIn("Pending.Event=Event", queue)
        self.assertIn("Pending.FrontierReceipt=LastNativeBattleReceipt", queue)
        self.assertIn("LastNativeBattleReceipt==Pending.FrontierReceipt", publish)
        notify = publish.index("OnNativeBattleStateCommitted.Broadcast(Publication.State,Publication.Event.EventId)")
        self.assertLess(publish.index("HandoffActiveSessionsForCombat"), notify)
        self.assertLess(publish.index("RefreshNativeCombatHandoffCheckpoint(Error)"), notify)
        self.assertLess(publish.index("if (!IsCurrent())", publish.index("RefreshNativeCombatHandoffCheckpoint(Error)")), notify)


if __name__ == "__main__":
    unittest.main()
