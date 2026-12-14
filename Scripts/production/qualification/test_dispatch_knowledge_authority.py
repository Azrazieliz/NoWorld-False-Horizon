"""Portable source wiring guard for Dispatch plan admission."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/World/OGDispatchAuthored.cpp")


class DispatchKnowledgeAuthorityTests(unittest.TestCase):
    def setUp(self):
        self.text = SOURCE.read_text(encoding="utf-8")
        self.evaluate = self.text.split("bool OGDispatchAuthored::Evaluate(", 1)[1]

    def test_authored_effect_origin_is_the_origin_used_for_holding_access(self):
        settlement = SOURCE.with_name("OGGatheringDispatch.cpp").read_text(encoding="utf-8")
        self.assertIn("ReadAuthority(Store,Order,Plan.Territory,Plan.Origin,Tick,", settlement)
        self.assertIn("HasHoldingAccess(Store,Order.OwnerEntityId,Territory,Origin,Tick,Access,Error)", settlement)
        self.assertIn("IsActiveOwned(Store,Order.OwnerEntityId,Participant,Tick,Owned,Error)", settlement)
        self.assertLess(settlement.index("ReadAuthority(Store,Order,Plan.Territory,Plan.Origin,Tick,"),
                        settlement.index("Evaluate(Store,Order,Context,Plan.Origin,Current.ScheduleId,"))
        self.assertIn("Evaluate(Store,Order,Context,Plan.Origin,Current.ScheduleId,", settlement)
        origin_check = 'ReadDispatchId(*Plan,TEXT("origin"),Origin) || Origin!=HoldingOrigin'
        self.assertLess(self.evaluate.index(origin_check), self.evaluate.index("Store.SetResourceBalance("))

    def test_numeric_fields_are_exact_before_any_world_write(self):
        for key in ("knowledge_level", "knowledge_confidence"):
            self.assertIn(f'ReadExactDispatchInt32(*Plan,TEXT("{key}"),', self.evaluate)
        self.assertIn("Number!=static_cast<int32>(Number)", self.text)
        self.assertLess(self.evaluate.index("!IsDispatchKnowledgeEffect(KnowledgeKey,"),
                        self.evaluate.index("Store.SetResourceBalance("))

    def test_saved_and_authored_effects_share_semantics_without_rejecting_inactive_defaults(self):
        self.assertIn("Key.IsNone() || (bHasSummary", self.text)
        self.assertIn("!IsDispatchKnowledgeEffect(D.KnowledgeFactKey,", self.text)
        self.assertIn("bReveal && !IsDispatchLocationKnowledgeLevel(KnowledgeLevel)", self.evaluate)
        self.assertIn("Key!=FOGSharedWorldStateService::LocationKnowledgeFactKey()", self.text)


if __name__ == "__main__":
    unittest.main()
