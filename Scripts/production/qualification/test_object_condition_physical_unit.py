"""Portable contract: a per-item repair cannot rewrite an aggregate stack."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp").read_text()


class ObjectConditionPhysicalUnit(unittest.TestCase):
    def test_existing_physical_authority_quotes_exact_one_unit(self):
        proof = SOURCE.split("bool QuoteSinglePhysicalSubject(", 1)[1].split("bool ReadParty(", 1)[0]
        self.assertIn("FOGPhysicalItemStack::Read(Store,Item,Placement,Error)", proof)
        self.assertIn("Placement.Amount!=1", proof)
        self.assertIn("Placement.ContainerId.ToString()", proof)
        self.assertIn("LexToString(Placement.Amount)", proof)

    def test_both_condition_and_grade_mutation_require_the_same_physical_subject(self):
        repair = SOURCE.split("if (D.Kind==EOGObjectActionKind::Repair)", 1)[1].split(
            "if (D.Kind==EOGObjectActionKind::Enhance)", 1)[0]
        enhancement = SOURCE.split("if (D.Kind==EOGObjectActionKind::Enhance)", 1)[1].split(
            "TSet<FOGEntityId> PractitionerEquipment;", 1)[0]
        for branch in (repair, enhancement):
            self.assertIn("QuoteSinglePhysicalSubject(Store,*Item,Quote,Out.MissingRequirements,Error)", branch)
        apply = SOURCE.split("bool FOGObjectActionService::ApplyImpl(", 1)[1]
        self.assertLess(apply.index("Preview(D,Reviewed.Context,Tick,Fresh,Error)"),
                        apply.index("Store.SetResourceBalance"))
