"""Portable causal ordering guard for authored Dispatch and Director receipts."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class DispatchDirectorEffectTimeTests(unittest.TestCase):
    def test_completion_cannot_precede_the_actual_specialized_consequence(self):
        cpp = (SRC / "Runtime/OGCanonicalClockRuntime.cpp").read_text()
        terminal = cpp.split("if (!Resolver(Store, Entry.Schedule,", 1)[1]
        effect = terminal.index("FOGGatheringDispatch::ReadClockSettlementTick(")
        self.assertIn("Entry.Action.ResolverKey == FOGDispatchService::AuthoredResolverKey()", terminal)
        self.assertLess(effect, terminal.index("Director.CompleteScheduleWithAuthority("))
        self.assertIn("CompletionTick = FMath::Max(CompletionTick, SettlementTick)", terminal)

    def test_clock_proof_matches_exact_order_outcome_and_activation_window(self):
        cpp = (SRC / "World/OGGatheringDispatch.cpp").read_text()
        proof = cpp.split("bool FOGGatheringDispatch::ReadClockSettlementTick(", 1)[1].split(
            "bool FOGGatheringDispatch::Resolve(", 1)[0]
        for marker in ("TryReadWorldEvent(Schedule.ScheduleId", "Receipt.EventId != Schedule.ScheduleId",
                       "Receipt.PrimaryEntity != Order.OwnerEntityId", "Receipt.PayloadJson != Outcome",
                       "Receipt.WorldTick < ActivationTick", "Receipt.WorldTick > ObservedTick",
                       "!Receipt.RelatedEntities.Contains(OrderId)", "Order.ResultJson != Outcome"):
            self.assertLess(proof.index(marker), proof.index("OutTick = Receipt.WorldTick"))


if __name__ == "__main__":
    unittest.main()
