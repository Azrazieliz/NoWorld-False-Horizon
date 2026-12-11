"""Portable wiring for unique, current native non-player scene bodies."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Interaction/OGFoundationInteractionHost.cpp"


class AuthoredInteractionNpcBodyCustodyTests(unittest.TestCase):
    def test_selection_does_not_pick_an_arbitrary_duplicate_body(self):
        text = SOURCE.read_text(encoding="utf-8")
        refresh = text.split("void UOGFoundationInteractionHost::RefreshProductionSelection(", 1)[1]
        self.assertIn("AmbiguousBodies.Add(Participant.Character.EntityId)",refresh)
        self.assertLess(refresh.index("AvailableParticipants.RemoveAll"),refresh.index("AvailableParticipants.Sort"))

    def test_entry_rechecks_exact_real_npc_body_before_any_staging_effect(self):
        text = SOURCE.read_text(encoding="utf-8")
        proof = text.split("bool ValidateUniqueAuthoredBodies(",1)[1].split("bool HasExplicitFoundationFixtures(",1)[0]
        for marker in ("GetBoundCanonicalEntityId()", "Canonical->GetProjection().Context.EntityId",
                       "const auto* Previous=Claims.Find(Id)", "Ambiguous.Add(Id)", "BuildParticipant(Binding.Role",
                       "Current.Character.OwnerEntityId!=Binding.Character.OwnerEntityId",
                       "Current.Character.ManifestationId!=Binding.Character.ManifestationId",
                       "Current.RigFamilyId!=Binding.RigFamilyId"):
            self.assertIn(marker,proof)
        entry = text.split("bool UOGFoundationInteractionHost::EnterAuthored(",1)[1]
        self.assertIn("!bNeutralFixture && !ValidateUniqueAuthoredBodies(Entry,Error)",entry)
        self.assertLess(entry.index("ValidateUniqueAuthoredBodies(Entry,Error)"),entry.index("Runtime->Enter("))


if __name__ == "__main__":
    unittest.main()
