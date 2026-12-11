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
        self.assertIn("SetGrandEventPayload(Event,bExistingSeat?&ExistingSeat:nullptr,&Seat,NAME_None,OutError)", cpp)
        self.assertIn("SetGrandEventPayload(Event,&Seat,nullptr,Reason,OutError)", cpp)
        for signature in ("::AppointGrandSeat(", "::VacateGrandSeat("):
            writer = cpp.split(signature, 1)[1]
            self.assertLess(writer.index("SetGrandEventPayload("), writer.index("Store.AppendWorldEvent("))
            self.assertLess(writer.index("Store.AppendWorldEvent("), writer.index("Store.CommitTransaction("))
