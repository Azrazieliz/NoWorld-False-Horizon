"""Portable source contract for current canonical diplomacy and authored replies."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"
SRC = (ROOT / "World/OGRulerDiplomacyService.cpp").read_text()


class DiplomacyCausalInputsTests(unittest.TestCase):
    def test_only_as_of_contacts_and_replies_may_be_presented(self):
        for marker in ("Fact.LearnedWorldTick>AsOfWorldTick", "Fact.UpdatedWorldTick>AsOfWorldTick",
                       "Fact.EvidenceWorldTick>AsOfWorldTick", "Event.WorldTick>AsOfWorldTick"):
            self.assertIn(marker, SRC)
        ui = (ROOT / "UI/OGGate12NativeRulerDiplomacy.cpp").read_text()
        self.assertIn("ReadFactions(Session.BoundRulerId,Led,Known,Error,WorldTick)", ui)
        self.assertIn("ReadRecentReplies(Session.BoundRulerId,DiplomacyOwnFaction,DiplomacyOtherFaction,Replies,Error,WorldTick)", ui)

    def test_commit_and_policy_conditions_cannot_borrow_future_relationships(self):
        self.assertIn("Link.UpdatedWorldTick>AsOfWorldTick", SRC)
        self.assertIn("Reverse.UpdatedWorldTick>AsOfWorldTick", SRC)
        self.assertIn("Previous.WorldTick>Tick", SRC)
        self.assertIn("Reviewed.Action,Fresh,Error,Tick", SRC)
        self.assertIn("Requester,Responder,Decision,Error,Tick", SRC)
        policy = (ROOT / "World/OGFactionDiplomacyPolicy.cpp").read_text()
        self.assertIn("Row.UpdatedWorldTick>AsOfWorldTick", policy)
        self.assertLess(policy.index("Row.UpdatedWorldTick>AsOfWorldTick"),
                        policy.index("(Found && Row.bActive)!=Link.bMustBeActive"))


if __name__ == "__main__":
    unittest.main()
