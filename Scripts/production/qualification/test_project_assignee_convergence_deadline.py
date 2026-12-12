"""Portable chronology guards for the real Project assignee and training path."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGProjectService.cpp"


class ProjectAssigneeConvergenceDeadlineTests(unittest.TestCase):
    def test_retirement_requires_exact_join_and_never_uses_future_tombstone(self):
        cpp = SOURCE.read_text()
        proof = cpp.split("bool ReadProjectAssigneeAtDeadline(", 1)[1].split(
            "bool ReadTrainingLearners(", 1)[0]
        self.assertIn("Store.ListCharacterConvergencesByIdentity(Copy.IdentityId", proof)
        self.assertIn("Store.ListCharacterConvergenceSources(Convergence.ConvergenceId", proof)
        self.assertIn("Source.SourceManifestationId == Copy.ManifestationId", proof)
        self.assertIn("Source.ConvergenceId == Convergence.ConvergenceId", proof)
        self.assertIn("Convergence.WorldTick >= Copy.AcquisitionWorldTick", proof)
        self.assertIn("RetiredAt.GetValue() <= Deadline", proof)
        self.assertEqual(proof.count("OutLive = false"), 2)
        self.assertIn("OutLive.Reset()", proof)

    def test_training_and_shared_role_gate_do_not_publish_uncertain_failure(self):
        cpp = SOURCE.read_text()
        training = cpp.split("bool ReadTrainingLearners(", 1)[1].split("bool ApplyTraining(", 1)[0]
        self.assertLess(training.index("ReadProjectAssigneeAtDeadline("), training.index("if (!LiveAtDeadline.IsSet())"))
        self.assertLess(training.index("if (!LiveAtDeadline.IsSet())"), training.index("Learners.AddUnique("))
        roles = cpp.split("if (Unmet.IsEmpty() && !Plan.RequiredAssignmentRoles.IsEmpty())", 1)[1].split(
            "FOGEcologySourceState Destination", 1)[0]
        self.assertIn("UnknownRoles.Add(Assignment.RoleId)", roles)
        self.assertLess(roles.index("if (!FilledRoles.Contains(Role))"), roles.index("if (UnknownRoles.Contains(Role))"))
        self.assertLess(roles.index("if (UnknownRoles.Contains(Role))"),
                        roles.index('Unmet = TEXT("Requires a current available character assignment'))
        self.assertIn("Phase.ResolveWorldTick, LiveAtDeadline", roles)
        self.assertIn("ReadIndividual(Assignment.AssigneeEntityId,Phase.ResolveWorldTick,Individual,Error)", roles)
        self.assertIn("if (Unmet.IsEmpty() && bUnprovedRole)", roles)


if __name__ == "__main__":
    unittest.main()
