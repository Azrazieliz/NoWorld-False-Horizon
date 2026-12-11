"""Portable writer/checkpoint custody for a held World cast's deterministic seed."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class WorldCastSeedWitness(unittest.TestCase):
    def test_seed_uses_original_pre_effect_frontier_and_writer_records_it(self):
        writer = (SOURCE / "OGWorldAbilityRuntime.cpp").read_text()
        start = writer.split("bool FOGTurnBattle::BeginWorldAbility", 1)[1]
        self.assertLess(start.index("const int64 SeedSequence=Log.GetNextSequence()"), start.index("ExecuteNativeEffects"))
        self.assertIn("BuildWorldCastSeed(State.BattleId,Root.SourceUnitId,Root.SkillId,SeedSequence)", start)
        self.assertIn('Receipt->SetStringField(TEXT("seed_sequence_exact"),LexToString(SeedSequence))', start)

    def test_recovery_verifies_exact_seed_with_retained_witness_and_reuses_start_marker(self):
        recovery = (SOURCE / "OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("ActionText!=C.Root.ActionId.ToString()", recovery)
        self.assertIn("SeedSequence>E.Sequence", recovery)
        self.assertIn("C.Seed!=FOGTurnBattle::BuildWorldCastSeed", recovery)
        self.assertIn("Index>RetainedStart", recovery)
        self.assertIn("Payload->HasField", recovery)


if __name__ == "__main__":
    unittest.main()
