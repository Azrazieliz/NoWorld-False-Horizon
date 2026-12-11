"""Portable wiring guard for combat reward claim replay provenance."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGCombatRewardDefinition.cpp"


class CombatRewardReplayProofTests(unittest.TestCase):
    def test_prior_award_is_backed_by_its_finishing_and_inventory_receipts(self):
        text = SOURCE.read_text(encoding="utf-8")
        verify = text.split("bool CheckPriorReward(", 1)[1].split(
            "bool UOGCombatRewardDefinition::ValidateDefinition_Implementation", 1)[0]
        for field in ("enemy_id", "enemy_life_id", "battle_id", "completion_event_id",
                      "inventory_event_id", "definition_id", "action_id", "ruler_id"):
            self.assertIn(f'TEXT("{field}")', verify)
        for condition in ("Store.TryReadWorldEvent(Completion,Found,Finish,Error)",
                          "Store.TryReadWorldEvent(Inventory,Found,Grant,Error)",
                          "Grant.WorldTick!=Award.WorldTick", "Finish.WorldTick!=Award.WorldTick",
                          'Grant.EventType!=TEXT("object_action_applied")', "GrantedAction!=Definition",
                          "IsRewardCompletionType(Finish.EventType)"):
            self.assertIn(condition, verify)
        replay = text.split("if (Claimed)", 1)[1]
        self.assertLess(replay.index("CheckPriorReward("), replay.index("continue;"))
        self.assertLess(replay.index("if (Already)"), replay.index("Store.AppendWorldEvent(Award"))


if __name__ == "__main__":
    unittest.main()
