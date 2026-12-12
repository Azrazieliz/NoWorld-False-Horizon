"""Portable call-path check for authored accepted-start effect reactions."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class WorldAcceptedStartReactions(unittest.TestCase):
    def test_started_effect_queue_is_flushed_before_resolving_and_committing(self):
        source = (SOURCE / "OGWorldAbilityRuntime.cpp").read_text()
        start = source.split("bool FOGTurnBattle::BeginWorldAbility(", 1)[1]
        start = start.split("bool FOGTurnBattle::ApplyWorldAbilityStep(", 1)[0]
        self.assertLess(start.index("ExecuteNativeEffects(Root,true,Rng,Error,1)"), start.index("Candidate.WorldCasts.Add"))
        flush = start.index("Candidate.FlushTriggerRuntimeQueueToBattleQueue()")
        self.assertLess(start.index("Candidate.Log.Append"), flush)
        self.assertLess(flush, start.index("Candidate.ResolveNativeReactions"))
        self.assertLess(start.index("Candidate.ResolveNativeReactions"), start.index("CommitCombatCandidate"))

    def test_effect_event_producer_queues_through_existing_runtime(self):
        effect = (SOURCE / "OGTurnBattleNativeEffects.cpp").read_text()
        self.assertIn("QueueTriggerEvent(Trigger,Source,Target,Skill,Sequence)", effect)
        battle = (SOURCE / "OGTurnBattle.cpp").read_text()
        self.assertIn("TriggerRuntime.QueueForEvent(Context,&Evaluate,&Admitted)", battle)
        self.assertIn("IsNativePassiveCurrentlyOwned(B.OwnerUnitId,Native->PassiveSkillId)", battle)
        self.assertIn("TriggerRuntime.DrainQueuedActions()", battle)


if __name__ == "__main__":
    unittest.main()
