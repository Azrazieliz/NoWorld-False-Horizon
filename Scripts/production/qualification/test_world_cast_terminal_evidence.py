"""Portable causality contract for World casts settling inside clock commits."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class WorldCastTerminalEvidence(unittest.TestCase):
    def test_exact_terminal_owner_ids_are_carried_into_the_world_receipt(self):
        writer = (SOURCE / "Combat/OGWorldAbilityRuntime.cpp").read_text()
        self.assertIn("SetWorldTerminalPayload(Root.ActionId,true", writer)
        self.assertIn("SetWorldTerminalPayload(Cast.Root.ActionId,false", writer)
        self.assertIn('Receipt->SetStringField(TEXT("world_terminal_cast_id"),ActionId.ToString())', writer)
        journal = (SOURCE / "Runtime/OGGameCoreCombatOperations.cpp").read_text()
        self.assertIn('Payload->SetArrayField(TEXT("world_cast_terminals"),MoveTemp(Terminals))', journal)
        self.assertIn("SeenTerminals.Contains(CastId)", journal)

    def test_cancelled_cast_is_never_a_successful_skill_witness(self):
        checkpoint = (SOURCE / "Combat/OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn('Terminal->TryGetBoolField(TEXT("world_cast_cancelled"),Cancelled)', checkpoint)
        self.assertIn("if (!Cancelled) ResolvedSkillReceipts.Add", checkpoint)


if __name__ == "__main__":
    unittest.main()
