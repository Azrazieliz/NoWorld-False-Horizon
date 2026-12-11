"""Portable barrier-depletion causal ordering regression."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"

class BarrierDepletionCausalityTests(unittest.TestCase):
    def test_existing_absorption_order_is_the_only_depletion_source(self):
        source = (SRC / "OGTurnBattleNativeEffects.cpp").read_text()
        body = source.split("FOGTurnBattle::ConsumeNativeVitalityLayers", 1)[1].split(
            "FOGTurnBattle::AllocateNativeOverhealing", 1)[0]
        sorted_at = body.index("Layers.Sort")
        consume = body.index("for (const int32 Index:Layers)", sorted_at)
        actual = body.index("Used.GetSign()>0", consume)
        queue = body.index("Depleted.Add(I.InstanceId)", actual)
        flush = body.index("for (const FOGEntityId& InstanceId:Depleted)", queue)
        remove = body.index("NativeEffects.RemoveAt(At)", flush)
        emit = body.index('TEXT("depleted")', remove)
        self.assertIn("EOGNativeEffectMechanic::Barrier", body[actual:queue])
        self.assertIn("Candidate.InstanceId==InstanceId", body[flush:remove])
        self.assertLess(queue, emit)
        self.assertNotIn("NativeEffects.Num()-1", body)

if __name__ == "__main__":
    unittest.main()
