"""Portable contract: source-bearing location facts recheck the actual Dispatch report."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class DispatchLocationReportReadProof(unittest.TestCase):
    def test_consumers_share_the_exact_producer_evidence_check(self):
        src = (ROOT / "Source/OfflineGame/Private/World/OGSharedWorldStateService.cpp").read_text(
            encoding="utf-8"
        )
        reader = src.split("bool FOGSharedWorldStateService::TryReadLocationKnowledge(", 1)[1]
        reader = reader.split("bool FOGSharedWorldStateService::UpdatePhysicalPresence(", 1)[0]
        self.assertIn("Fact.SourceEventId.IsValid()", reader)
        self.assertIn("Fact.EvidenceWorldTick != Fact.UpdatedWorldTick", reader)
        self.assertIn("MatchesLocationDiscoveryReceipt(Store, Fact.SourceEventId, KnowledgeOwnerId", reader)
        self.assertEqual(src.count("MatchesLocationDiscoveryReceipt("), 3)
