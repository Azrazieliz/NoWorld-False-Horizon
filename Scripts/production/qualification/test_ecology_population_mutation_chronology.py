"""Portable authority contract for shared ecology population changes."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class EcologyPopulationMutationHistoryTests(unittest.TestCase):
    def test_exact_change_tick_and_reread_fence_protect_population_state(self):
        src = (WORLD / "OGEcologySourceState.cpp").read_text(encoding="utf-8")
        self.assertIn('TEXT("population_changed_world_tick_exact")', src)
        self.assertIn("LexToString(LastPopulationMutationTick.GetValue()) != Exact", src)
        self.assertIn("LastPopulationMutationTick.GetValue() > Tick", src)
        write = src.split("::Write(", 1)[1].split("::IsKnownTo(", 1)[0]
        self.assertIn("CurrentRevision != ReadRevision", write)
        self.assertIn("if (bRemoved != bRemove)", write)
        self.assertIn("Store.UpsertEntity(Id, RecordKind, Tick,", write)

    def test_physical_gathering_and_restoration_share_one_checked_mutation(self):
        for file, use in (
                ("OGGate02R1EcologyMutation.cpp", "Population.Write(*Store,true,CanonicalTick,OutError)"),
                ("OGPackagedEcologySource.cpp", "State.Write(Store,true,Tick,Error)"),
                ("OGGatheringDispatch.cpp", "Source.Write(Store, true, Tick, Error)"),
                ("OGProjectService.cpp", "Destination.Write(Store, false, Phase.ResolveWorldTick, Error)"),
                ("OGProjectService.cpp", "Donor.RequirePopulationStateAt(Phase.ResolveWorldTick, Error)")):
            with self.subTest(file=file):
                self.assertIn(use, (WORLD / file).read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
