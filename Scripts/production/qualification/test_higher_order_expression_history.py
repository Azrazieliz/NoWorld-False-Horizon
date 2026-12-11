from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Progression/OGHigherOrderProgressionService.cpp"


class HigherOrderExpressionHistoryTests(unittest.TestCase):
    def test_exact_unlock_and_evolution_history_share_the_canonical_write(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        helper = cpp.split("bool AppendHigherOrderHistory(", 1)[1].split("// AF.2", 1)[0]
        self.assertIn('TEXT("unlocked_world_tick_exact"),LexToString(UnlockedTick)', helper)
        self.assertIn("Event.PrimaryEntity=Entity; Event.WorldTick=Tick; Event.bChronicleEligible=true", helper)
        self.assertIn("Store.AppendWorldEvent(Event,Error)", helper)
        fantasm, personal = cpp.split("::UnlockOrEvolveWorldFantasm(", 1)[1].split(
            "::UnlockOrEvolveProtagonistWorldManifestation(", 1)
        for writer, upsert in [(fantasm, "UpsertManifestationWorldFantasmState"),
                               (personal, "UpsertProtagonistWorldManifestationState")]:
            markers = ("Store.BeginTransaction(", "const bool Changed=!Existing", "Store."+upsert,
                       "Changed && !AppendHigherOrderHistory(", "Store.CommitTransaction(")
            positions = [writer.index(marker) for marker in markers]
            self.assertEqual(positions, sorted(positions))
        self.assertIn("NormalizeHigherOrderJson(State.ProvenanceStateJson),OutError", personal)
        self.assertIn("State.UnlockedWorldTick,State.UpdatedWorldTick,State.GradeId", fantasm)
