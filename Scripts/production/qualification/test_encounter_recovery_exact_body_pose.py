"""Portable call-path checks for saved body pose and movement before activation."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGGameCoreEncounterRecovery.cpp"


class RecoveryExactBodyPoseTests(unittest.TestCase):
    def test_exact_native_pose_and_movement_are_observed_before_activation(self):
        cpp = SOURCE.read_text().split("::CompleteNativeWorldRecovery(", 1)[1]
        for exact in ("Actor.GetActorTransform().Equals(Body.Transform)", "if (!Movement)",
                      "Movement->MovementMode==static_cast<EMovementMode>(Body.MovementMode)",
                      "Movement->CustomMovementMode==Body.CustomMovementMode", "Movement->Velocity.Equals(Body.Velocity)",
                      "BodyMatchesSavedState(*Placed.Get(),Body)", "BodyMatchesSavedState(*Actor,Body)",
                      "Actor!=Placed.Actor.Get()", "IsRequiredBody(Body.UnitId)"):
            self.assertIn(exact, cpp)
        self.assertLess(cpp.index("BodyMatchesSavedState(*Actor,Body)"), cpp.index("ResumePreparedRecoveredCast("))
        self.assertLess(cpp.index("ResumePreparedRecoveredCast("), cpp.index("bNativeRecoveryAwaitingWorld=false"))
        self.assertIn("continue; // An optional, inactive body may still be unstreamed.", cpp)
