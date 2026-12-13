"""Portable checks that physical movement authorization stays inside its write."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGFoundationWorldSimulationRuntime.cpp"


class WorldMovementTransactionAuthorityTests(unittest.TestCase):
    def test_activation_and_checkpoint_revalidate_constitution_under_the_root_write(self):
        src = SOURCE.read_text()
        for signature, end, mutation in (
            ("::ActivateDue(", "::Checkpoint(", "ActivateDueContentWithAuthority("),
            ("::Checkpoint(", "::CheckpointControlled(", "UpdatePhysicalPresence("),
        ):
            with self.subTest(signature=signature):
                body = src.split(signature, 1)[1].split(end, 1)[0]
                self.assertLess(body.index("ReadMovementAuthority(D, Expected.EntityId, Proof"),
                                body.index("Transaction.Begin"))
                self.assertLess(body.index("Transaction.Begin"),
                                body.index("CheckTransactionalMovementAuthority"))
                self.assertLess(body.index("CheckTransactionalMovementAuthority"), body.index(mutation))
        self.assertIn("FOGCharacterConstitutionQuery::ResolveInActionTransaction(Store", src)

    def test_exact_completed_checkpoint_remains_idempotent(self):
        src = SOURCE.read_text()
        body = src.split("::Checkpoint(", 1)[1].split("::CheckpointControlled(", 1)[0]
        self.assertLess(body.index('Current.Schedule.Status == TEXT("completed")'),
                        body.index("CheckTransactionalMovementAuthority"))

    def test_stationary_controlled_return_can_anchor_without_moving_presence(self):
        src = SOURCE.read_text()
        body = src.split("::CheckpointControlled(", 1)[1]
        position = body.index("if (bPositionChanged)")
        write = body.index("UpdatePhysicalPresence(")
        proof = body.index("FindUniqueEffectiveTerritoryAtLocation(")
        anchor = body.index("SetManifestationAnchor(")
        no_op = body.index("if (!bPositionChanged && !bMotionChanged && AnchoredCopies.IsEmpty())")
        receipt = body.index("Store.AppendWorldEvent(")
        self.assertLess(position, write)
        self.assertLess(write, proof)
        self.assertLess(proof, anchor)
        self.assertLess(anchor, no_op)
        self.assertLess(no_op, receipt)
        self.assertIn("Current.EntityId == Current.LocalRulerId", body)
