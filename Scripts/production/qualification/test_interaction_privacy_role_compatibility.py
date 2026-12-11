"""Portable wiring for presentation-independent source role admission."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp"


class PrivacyRoleCompatibilityTests(unittest.TestCase):
    def test_logical_source_role_checks_are_not_skipped_by_privacy_or_asset_state(self):
        text = SOURCE.read_text(encoding="utf-8")
        proof = text.split("bool ValidateSynchronizedSourceRoles(", 1)[1].split("bool ValidatePatches(", 1)[0]
        self.assertIn("Node.ResolveAnimationBinding(Participant,Binding,Error)",proof)
        self.assertIn("SourceRoles.Contains(Binding->SharedSceneRole)",proof)
        self.assertIn("Node.RolePlacements.ContainsByPredicate",proof)
        self.assertNotIn("Privacy",proof)
        self.assertNotIn("LoadOptional",proof)
        enter = text.split("bool FOGSystemicInteractionRuntime::Enter(", 1)[1]
        self.assertLess(enter.index("ValidateSynchronizedSourceRoles("),enter.index("PrepareActionPresentation("))
        start = text.split("bool FOGSystemicInteractionRuntime::StartNode(", 1)[1]
        self.assertLess(start.index("ValidateSynchronizedSourceRoles("),start.index("PrepareActionPresentation("))

    def test_masking_does_not_invoke_native_constraint_presentation(self):
        text = SOURCE.read_text(encoding="utf-8")
        self.assertIn("if (Node && Presentation && !Entry.bPrivacyPresentation) for",text)
        self.assertIn("if (Presentation && !Entry.bPrivacyPresentation) for",text)


if __name__ == "__main__":
    unittest.main()
