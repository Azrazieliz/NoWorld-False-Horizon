"""Portable source contract for as-of acquired participants in Project phases."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SRC = (ROOT / "Source/OfflineGame/Private/World/OGProjectService.cpp").read_text()


class ProjectAssignmentAcquisitionTests(unittest.TestCase):
    def test_assignment_writer_requires_actual_acquisition_before_reserving(self):
        writer = SRC.split("bool FOGProjectService::SetOwnedPhaseAssignment(", 1)[1]
        self.assertIn("bAssigned && (!Copy.IsLiveLifecycle() || Copy.AcquisitionWorldTick < 0 || Copy.AcquisitionWorldTick > Tick)", writer)
        self.assertLess(writer.index("Copy.AcquisitionWorldTick > Tick"), writer.index("Store.UpsertProjectAssignment(Assignment"))

    def test_legacy_roles_and_dated_training_cannot_borrow_future_manifests(self):
        phase = SRC.split("bool SettleConditionalPhase(", 1)[1]
        self.assertIn(
            "Assigned.AcquisitionWorldTick <= (bHasAssignmentTick ? AssignmentTick : Phase.ResolveWorldTick)", phase
        )
        self.assertIn("Assigned.AcquisitionWorldTick >= 0", phase)
        learners = SRC.split("bool ReadTrainingLearners(", 1)[1].split("bool ApplyTraining(", 1)[0]
        self.assertIn("Learner.AcquisitionWorldTick < 0 || Learner.AcquisitionWorldTick > Tick", learners)

    def test_native_assignment_carries_selected_site_and_exact_issued_order(self):
        writer = SRC.split("bool FOGProjectService::SetOwnedPhaseAssignment(", 1)[1]
        proof = writer.index("ListOwnedProjects(Owner, ExpectedIssuedLocation, Issued, Error, ProjectId)")
        self.assertIn("Project.LocationId != ExpectedIssuedLocation", writer)
        self.assertLess(writer.index("BeginTransaction("), proof)
        self.assertLess(proof, writer.index("Store.UpsertProjectAssignment(Assignment, Error, &Authority)"))
        native = ROOT / "Source/OfflineGame/Private/UI/OGGate12NativeRulerProjects.cpp"
        slot = native.read_text().split(".SetOwnedPhaseAssignment(", 1)[1].split("ProjectOrderFeedback", 1)[0]
        self.assertIn("Holding->RootLocationId", slot)



if __name__ == "__main__":
    unittest.main()
