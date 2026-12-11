"""Portable wiring for authored interaction environment staging."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp"


class InteractionAuthoredAnchorPriorityTests(unittest.TestCase):
    def test_authored_nearby_environment_precedes_generic_initial_staging(self):
        text = SOURCE.read_text(encoding="utf-8")
        stage = text.split("bool FOGSystemicInteractionRuntime::SolveStaging(", 1)[1].split(
            "bool FOGSystemicInteractionRuntime::Restage(", 1)[0]
        self.assertIn("bPreferAuthoredAnchor && !AnchorTag.IsNone()",stage)
        self.assertIn("FVector::DistSquared",stage)
        self.assertLess(stage.index("Anchors.Append(Nearby.GetData(), PreferredCount)"),
                        stage.index("Anchors.Add(FTransform(FQuat::Identity, Preferred))"))
        self.assertIn("for (int32 Index = PreferredCount; Index < Nearby.Num(); ++Index)",stage)
        self.assertIn("OverlapAnyTestByObjectType",stage)

    def test_explicit_restaging_preserves_requested_position_order(self):
        text = SOURCE.read_text(encoding="utf-8")
        self.assertIn("SolveStaging(Location, Node, Error, false)",text)


if __name__ == "__main__":
    unittest.main()
