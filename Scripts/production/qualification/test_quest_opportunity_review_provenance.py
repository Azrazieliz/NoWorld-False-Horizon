"""Portable contract: a missed opportunity derives from a really reviewed offer."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class QuestOpportunityReviewProvenance(unittest.TestCase):
    def test_only_confirmably_reviewed_offers_get_an_exact_observation_receipt(self):
        src = (ROOT / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text(
            encoding="utf-8"
        )
        review = src.split("bool FOGNarrativeService::RememberReviewedQuestOffer(", 1)[1]
        review = review.split("bool FOGNarrativeService::ReconcileQuestLifecycle(", 1)[0]
        self.assertIn("Fresh.ConfirmationToken != Token", review)
        self.assertIn('Payload->SetStringField(TEXT("observation_event_id"),Observation.EventId.ToString())', review)
        self.assertIn("Store.AppendWorldEvent(Observation,Error) &&", review)
        self.assertIn("Transaction.Commit()", review)

    def test_expiry_requires_exact_persisted_opportunity_witness_when_recorded(self):
        src = (ROOT / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn("VerifyQuestOpportunityEvidence(Store,Ruler,Quest.QuestId,Subject,Project,Payload,Hash,Error)", src)
        proof = src.split("bool VerifyQuestOpportunityEvidence(", 1)[1].split("bool VerifySavedQuestClosure(", 1)[0]
        for marker in ('State->HasField(TEXT("observation_event_id"))', "Event.PrimaryEntity==Ruler",
                       "Event.WorldTick==Project.StartWorldTick", "Content==Quest.ToString()",
                       "SubjectLookup", "RecordedHash==Hash"):
            self.assertIn(marker, proof)
