"""Portable wiring guard for combat-proven authored interaction entry."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Interaction/OGFoundationInteractionHost.cpp"


class NativePostCombatContextTests(unittest.TestCase):
    def test_explicit_native_post_combat_entry_reopens_owned_finishing_receipt(self):
        text = SOURCE.read_text(encoding="utf-8")
        gate = text.split("FOGEntityId UOGFoundationInteractionHost::GetAcceptedContextEvent(", 1)[1]
        proof, entry = gate.split("bool UOGFoundationInteractionHost::EnterAuthored(", 1)
        for marker in ("BoundStore->TryReadWorldEvent(Event.EventId", "Receipt.PrimaryEntity==BoundRulerId",
                       "Receipt.WorldTick==Event.WorldTick", 'TEXT("battle_id")', "Battle==Event.BattleId.ToString()",
                       'TEXT("battle_status_after")', "bCompletedBattle || Event.BattleStatus==EOGTurnBattleStatus::Completed",
                       "!SelectedDefinition.IsValid() && HasExplicitFoundationFixtures()"):
            self.assertIn(marker, proof)
        self.assertIn('Entry.Context==TEXT("post_combat")', entry)
        self.assertIn("!Entry.ContextEventId.IsValid() || Entry.ContextEventId!=GetAcceptedContextEvent(true)", entry)


if __name__ == "__main__":
    unittest.main()
