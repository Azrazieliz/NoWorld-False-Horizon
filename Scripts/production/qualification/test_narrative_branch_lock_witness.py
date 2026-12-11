"""Portable wiring guard for command-backed authored branch prerequisites."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp"


class NarrativeBranchLockWitnessTests(unittest.TestCase):
    def test_projected_branch_state_cannot_unlock_without_actual_accepted_choice(self):
        text = SOURCE.read_text(encoding="utf-8")
        witness = text.split("bool FindNarrativeBranchWitness(", 1)[1].split("bool Entity(", 1)[0]
        for field in ("Store.ListWorldEventsPage(Ruler,NarrativeReceiptType", "Event.PrimaryEntity!=Ruler",
                      "Event.WorldTick>Tick", "IsNarrativeReceiptSchema(Schema)",
                      'TEXT("branch_changes")', 'TEXT("branch_id")', 'TEXT("value_id")',
                      "Branch==Need.BranchId.ToString()", "Value==Need.ValueId.ToString()"):
            self.assertIn(field,witness)
        condition = text.split("for (const auto& Need : C.RequiredBranches)", 1)[1].split("C.RequiredEvents", 1)[0]
        self.assertIn("FindNarrativeBranchWitness(Store,Context.RulerId,Need,Tick",condition)
        self.assertIn("!Witness.EventId.IsValid()",condition)
        self.assertIn("StampEvent(Stamp,Witness)",condition)


if __name__ == "__main__":
    unittest.main()
