from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class RouteStateObservationTests(unittest.TestCase):
    def test_exact_writer_clock_does_not_replace_first_entry(self):
        dao = (SOURCE / "Persistence/OGSQLiteWorldStore.Progression.cpp").read_text()
        writer = dao.split("::UpsertManifestationRouteNode(", 1)[1].split("::ListManifestationRouteNodes(", 1)[0]
        self.assertLess(writer.index("BeginTransaction"), writer.index("ListManifestationRouteNodes("))
        self.assertIn("RouteObservationClockField,LexToString(Observed.GetValue())", writer)
        self.assertIn("ValidateCurrentRouteAt(", writer)
        self.assertIn("entered_world_tick = COALESCE(manifestation_route_nodes.entered_world_tick", writer)
        progression = (SOURCE / "Progression/OGCharacterProgressionService.cpp").read_text()
        self.assertIn("LexToString(Tick)!=Exact || Tick<0", progression)
        self.assertIn("!State->HasField(RouteObservationClockField)) return true", progression)
        self.assertIn("Observation.IsSet() && Observation.GetValue()>Tick", progression)

    def test_real_route_grants_and_consumers_use_distinct_observation(self):
        dev = (SOURCE / "Progression/OGCharacterDevelopmentService.cpp").read_text()
        self.assertIn("UpsertManifestationRouteNode(Node, Error, Tick)", dev)
        self.assertIn("ValidateCurrentRouteAt(*Evidence,AsOfWorldTick.GetValue(),Error)", dev)
        self.assertIn("ValidateCurrentRouteAt(*Previous,AsOfWorldTick.GetValue(),Error)", dev)
        grand = (SOURCE / "Progression/OGGrandConvergenceService.cpp").read_text()
        self.assertIn("UpsertManifestationRouteNode(Node,OutError,WorldTick)", grand)
        self.assertEqual(grand.count("ValidateCurrentRouteAt(Node,WorldTick,OutError)"), 2)
