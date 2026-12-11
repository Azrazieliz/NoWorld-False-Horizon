from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Progression/OGClassRecognitionService.cpp"


class GrandMandateHistoryCustodyTests(unittest.TestCase):
    def test_exact_previous_and_resulting_mandate_are_retained_by_both_writers(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        history = cpp.split("bool SetGrandEventPayload(", 1)[1].split("::RecognizeClass(", 1)[0]
        self.assertIn('TEXT("appointment_world_tick_exact"),LexToString(Seat.AppointedWorldTick)', history)
        self.assertIn('TEXT("bearer_entity_id"),Seat.BearerEntityId.ToString()', history)
        self.assertIn('TEXT("previous_mandate_state_json"),Before->MandateStateJson', history)
        self.assertIn('TEXT("mandate_state_json"),After->MandateStateJson', history)
        self.assertIn("SetGrandEventPayload(Event,bExistingSeat?&ExistingSeat:nullptr,&Seat,NAME_None,History.LatestOrdinal+1,OutError)", cpp)
        self.assertIn("SetGrandEventPayload(Event,&Seat,nullptr,Reason,History.LatestOrdinal+1,OutError)", cpp)
        for signature in ("::AppointGrandSeat(", "::VacateGrandSeat("):
            writer = cpp.split(signature, 1)[1]
            self.assertLess(writer.index("SetGrandEventPayload("), writer.index("Store.AppendWorldEvent("))
            self.assertLess(writer.index("Store.AppendWorldEvent("), writer.index("Store.CommitTransaction("))

    def test_same_tick_office_changes_have_durable_causal_order(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        self.assertIn('TEXT("grand_transition_ordinal_exact"),LexToString(Ordinal)', cpp)
        self.assertIn("OrdinalTicks.Contains(Ordinal)", cpp)
        self.assertIn("Ordinal!=PreviousOrdinal+1 || OrderedTick<PreviousTick", cpp)
        self.assertIn("Ordinal>History.LatestOrdinal", cpp)
        self.assertIn("History.bAmbiguousLatest", cpp)
        self.assertIn("MatchesGrandSeatReceipt(History,ExistingSeat)", cpp)
        self.assertIn("MatchesGrandSeatReceipt(History,Seat)", cpp)
        self.assertIn("Mandate.Equals(Seat.MandateStateJson,ESearchCase::CaseSensitive)", cpp)
        self.assertIn("History.Latest.PrimaryEntity!=Seat.BearerEntityId", cpp)
