"""Portable call-path checks for Dispatch's exact admitted policy and atomic resolution."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGDispatchService.cpp"


class DispatchAdmittedPolicyReceiptTests(unittest.TestCase):
    def test_policyless_compatibility_checks_the_actual_transaction_context(self):
        cpp = SOURCE.read_text()
        compat = cpp.split("::ResolveDispatch(", 1)[1].split("::ResolveDispatchWithPolicy(", 1)[0]
        self.assertNotIn("Store.ListDispatchObjectives(", compat)
        self.assertIn("const FOGDispatchResolutionContext& Context", compat)
        self.assertIn("Context.MandatoryObjectives.IsEmpty()", compat)
        self.assertIn("Context.SecondaryObjectives.IsEmpty()", compat)
        self.assertIn("Context.HardConstraints.IsEmpty()", compat)
        self.assertIn("Context.AbortPolicyJson", compat)

    def test_resolver_cannot_commit_against_a_changed_mission(self):
        cpp = SOURCE.read_text().split("::ResolveDispatchWithPolicy(", 1)[1]
        earlier, later = cpp.split("if (!Resolver(", 1)
        self.assertIn("EncodeAdmittedDispatchPolicy(OutDispatch,Objectives,Constraints)", earlier)
        self.assertIn("Store.TryReadDispatch(DispatchId,bUnchanged,Current,OutError)", later)
        self.assertIn("Store.ListDispatchObjectives(DispatchId,CurrentObjectives,OutError)", later)
        self.assertIn("Store.ListDispatchConstraints(DispatchId,CurrentConstraints,OutError)", later)
        self.assertLess(later.index("Equals(ReloadedJson,ESearchCase::CaseSensitive)"), later.index("Store.UpsertDispatch("))
        self.assertLess(later.index('SetObjectField(TEXT("admitted_policy"),AdmittedPolicy)'), later.index("Store.AppendWorldEvent("))
        self.assertIn("Store.RollbackTransaction(RollbackError)", earlier)

    def test_evidence_records_actual_ordered_clauses_and_exact_seed_and_clock(self):
        cpp = SOURCE.read_text().split("EncodeAdmittedDispatchPolicy(", 1)[1].split("::StartDispatch(", 1)[0]
        for exact in ("Dispatch.ParticipantEntityIds", "for (const auto& Objective:Objectives)",
                      "for (const auto& Constraint:Constraints)", 'TEXT("resolution_seed_exact")',
                      'TEXT("due_world_tick_exact")', "Dispatch.AbortPolicyJson", "Objective.bMandatory",
                      "Objective.StateJson", "Constraint.StateJson"):
            self.assertIn(exact, cpp)
