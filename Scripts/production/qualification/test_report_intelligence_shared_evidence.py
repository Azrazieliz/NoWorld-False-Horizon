"""Portable contract for shared provenance in real Reports and Intelligence."""
from pathlib import Path
import unittest

UI = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/UI"


class ReportIntelligenceSharedEvidence(unittest.TestCase):
    def test_both_projections_use_same_fact_proof(self):
        src = (UI / "OGUiViewModelService.cpp").read_text()
        world = (UI.parent / "World/OGSharedWorldStateService.cpp").read_text()
        verify = world.split("bool FOGSharedWorldStateService::VerifyKnowledgeEvidence(", 1)[1]
        self.assertIn("VerifyKnowledgeEvidence(Fact,AsOfWorldTick,Visible,Error)", src)
        self.assertIn("Fact.UpdatedWorldTick>AsOfWorldTick", verify)
        self.assertIn("MatchesTypedDispatchFact(Fact, Receipt)", verify)
        self.assertIn("TryReadLocationKnowledge", verify)
        self.assertIn("VerifyProjectedKnowledgeFact(Store,Fact,MAX_int64", src)
        report = (UI / "OGReportPresentation.cpp").read_text()
        self.assertLess(report.index("VerifyProjectedKnowledgeFact(Store,Fact,WorldTick"),
                        report.index("Out.Analysis.AddUnique"))

    def test_report_and_ack_are_causal_without_manufacturing_knowledge(self):
        src = (UI / "OGReportPresentation.cpp").read_text()
        self.assertIn("Report.CreatedWorldTick>WorldTick", src)
        self.assertIn("Report.AcknowledgedWorldTick<=WorldTick", src)
        self.assertIn("Source.WorldTick>Report.CreatedWorldTick", src)
        self.assertIn("Fact.SubjectEntityId.IsValid()", src)
        self.assertNotIn("UpsertKnowledgeFact", src)
