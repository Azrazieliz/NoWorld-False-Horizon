from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class FormStateObservationTests(unittest.TestCase):
    def test_exact_writer_clock_is_not_caller_provenance_or_first_unlock(self):
        dao = (SOURCE / "Persistence/OGSQLiteWorldStore.Progression.cpp").read_text()
        writer = dao.split("::UpsertManifestationForm(", 1)[1].split("::ListManifestationForms(", 1)[0]
        self.assertIn("Observed<RetainedObservation.Get(Previous->UnlockedWorldTick)", writer)
        self.assertIn("FormObservationClockField,LexToString(Observed)", writer)
        self.assertIn("unlocked_world_tick = manifestation_forms.unlocked_world_tick", writer)
        self.assertLess(writer.index("FormObservationClockField,LexToString(Observed)"),
                        writer.index("sqlite3_prepare_v2"))
        progression = (SOURCE / "Progression/OGCharacterProgressionService.cpp").read_text()
        self.assertIn("LexToString(Tick)!=Exact || Tick<Form.UnlockedWorldTick", progression)
        self.assertIn("!State->HasField(FormObservationClockField)) return true", progression)
        self.assertIn("Observation.Get(Form.UnlockedWorldTick)>Tick", progression)

    def test_live_authored_writers_and_consumers_use_distinct_observation(self):
        foundation = (SOURCE / "Runtime/OGFoundationCharacterRuntime.cpp").read_text()
        self.assertIn("UnlockOrUpdateForm(State, Tick, Error)", foundation)
        dev = (SOURCE / "Progression/OGCharacterDevelopmentService.cpp").read_text()
        self.assertIn("UpsertManifestationForm(Form, Error, Tick)", dev)
        grand = (SOURCE / "Progression/OGGrandConvergenceService.cpp").read_text()
        self.assertIn("UpsertManifestationForm(Form,OutError,WorldTick)", grand)
        self.assertEqual(grand.count("ValidateCurrentFormAt(Form,WorldTick,OutError)"), 2)
        progression = (SOURCE / "Progression/OGCharacterProgressionService.cpp").read_text()
        self.assertIn("ValidateCurrentFormAt(*Acquired,WorldTick,Error)", progression)
        body = (SOURCE / "Characters/OGCharacterConstitution.cpp").read_text()
        self.assertIn("*Form,AsOfWorldTick.GetValue(),Error", body)
