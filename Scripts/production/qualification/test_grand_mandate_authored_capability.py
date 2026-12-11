from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class GrandMandateAuthoredCapabilityTests(unittest.TestCase):
    def test_exact_receipted_current_office_is_distinct_from_mastery(self):
        cpp = (SOURCE / "Progression/OGClassRecognitionService.cpp").read_text()
        read = cpp.split("::ReadActiveMandateAt(", 1)[1].split("::VacateGrandSeat(", 1)[0]
        self.assertIn("CheckGrandChronology(Store,ClassId,Tick,Error,&History)", read)
        self.assertIn('Seat.SeatState!=TEXT("active") || Seat.BearerEntityId!=Bearer', read)
        self.assertIn("Found && !Copy.IsLiveLifecycle()) return true", read)
        self.assertIn("Mastery.RecognizedWorldTick>Seat.AppointedWorldTick", read)
        self.assertIn('Store.ListWorldEventsPage(Bearer,TEXT("class.grand_appointed")', read)
        self.assertIn("Event.WorldTick!=Seat.AppointedWorldTick || Event.PrimaryEntity!=Bearer", read)
        self.assertIn("FOGContentId(RecordedClass)==ClassId", read)
        self.assertNotIn("Mastery.AttainedTier", read)
        self.assertNotIn("Store.DeleteGrandClassSeat", read)
        self.assertNotIn("Store.UpsertGrandClassSeat", read)
        body = (SOURCE / "Characters/OGCharacterConstitution.cpp").read_text()
        condition = body.split("case EOGConstitutionConditionKind::GrandMandate:", 1)[1]
        condition = condition.split("case EOGConstitutionConditionKind::Skill:", 1)[0]
        self.assertIn("ReadActiveMandateAt(*AsOfStore,C.Id,P.Context.EntityId", condition)

    def test_current_mandate_must_match_latest_receipt_not_just_any_appointment(self):
        cpp = (SOURCE / "Progression/OGClassRecognitionService.cpp").read_text()
        read = cpp.split("::ReadActiveMandateAt(", 1)[1].split("::VacateGrandSeat(", 1)[0]
        self.assertLess(read.index("MatchesGrandSeatReceipt(History,Seat)"), read.index("Seat.BearerEntityId!=Bearer"))
        self.assertIn('History.Latest.EventType==TEXT("class.grand_vacated")', read)
        self.assertIn('Receipt->TryGetStringField(TEXT("bearer_entity_id"),RecordedBearer)', read)
        self.assertIn('Appointment==LexToString(Seat.AppointedWorldTick)', read)
        self.assertIn('Receipt->TryGetStringField(TEXT("mandate_state_json"),Mandate)', read)
        native = (SOURCE / "Tests/OGProgressionTests.cpp").read_text()
        self.assertIn("Unreceipted mandate alteration cannot grant the office",native)
        self.assertIn("Same-tick mandate revision uses exact causal order, not GUID order",native)
