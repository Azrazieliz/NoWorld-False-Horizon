"""Portable source contract for causal discovery from actual Dispatch settlement."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class DispatchLocationWitnessTests(unittest.TestCase):
    def test_only_successful_reveal_stages_exact_location_for_owning_resolution(self):
        plan = (ROOT / "OGDispatchAuthored.cpp").read_text()
        branch = plan.split("if (bSuccess && bReveal)", 1)[1].split("if (bSuccess && !KnowledgeKey", 1)[0]
        self.assertIn("OutLocationDiscovery = Level", branch)
        self.assertIn('TEXT("revealed_location_id"),Target.ToString()', branch)
        self.assertNotIn("RecordLocationDiscovery", branch)
        settlement = (ROOT / "OGGatheringDispatch.cpp").read_text()
        self.assertIn("bGathering || LocationDiscovery.IsSet()", settlement)
        self.assertLess(settlement.index("Store.AppendWorldEvent(Receipt,Error)"),
                        settlement.index("RecordLocationDiscovery("))
        self.assertLess(settlement.index("RecordLocationDiscovery("),
                        settlement.index("Store.CommitTransaction(Error)) return Rollback();\n    Outcome="))

    def test_shared_location_writer_verifies_and_retains_source_receipt(self):
        writer = (ROOT / "OGSharedWorldStateService.cpp").read_text()
        proof = writer.split("bool MatchesLocationDiscoveryReceipt(", 1)[1].split(
            "FName FOGSharedWorldStateService::LocationKnowledgeFactKey()", 1)[0]
        self.assertIn("Store.TryReadWorldEvent(ReceiptId", proof)
        self.assertIn("Event.PrimaryEntity == KnowledgeOwner", proof)
        self.assertIn("Event.WorldTick == WorldTick", proof)
        self.assertIn("Event.RelatedEntities.Contains(LocationId)", proof)
        self.assertIn('Event.EventType == TEXT("dispatch.authored_resolved")', proof)
        self.assertIn('TryGetStringField(TEXT("revealed_location_id"), Site) && Site == LocationId.ToString()', proof)
        self.assertIn("ReportedLevel == static_cast<int32>(Level)", proof)
        self.assertIn("MatchesLocationDiscoveryReceipt(Store, DiscoveryReceiptId, KnowledgeOwnerId", writer)
        self.assertIn("Fact.SourceEventId = DiscoveryReceiptId", writer)
        self.assertIn("Fact.EvidenceWorldTick = WorldTick", writer)
        self.assertIn("if (Level <= PriorLevel) return true;", writer)


if __name__ == "__main__":
    unittest.main()
