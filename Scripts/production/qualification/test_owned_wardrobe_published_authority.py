"""Portable call-path fixture for the existing wardrobe authority write."""
from pathlib import Path
import unittest

RULER=Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGGate12RulerSessionSubsystem.cpp"


class OwnedWardrobePublishedAuthority(unittest.TestCase):
    def setUp(self):
        self.body=RULER.read_text().split("::SelectOwnedWardrobeChoice(",1)[1].split(
            "::ResolveSelectedOwnedWorldPawn(",1)[0]

    def test_published_visual_and_actual_appearance_both_authorize_selected_wardrobe(self):
        for needle in ('AcquireConsumer(TEXT("character_visual")','AcquireConsumer(TEXT("appearance")',
                       "&Published->Entries[0]!=Entry","Appearance->IdentityId!=IdentityId",
                       "Appearance->WardrobeStateJsonField!=StateField","Wardrobe.WardrobeId==WardrobeChoice"):
            self.assertLess(self.body.index(needle),self.body.index("Runtime.SetPresentation("))

    def test_world_state_merge_and_lock_are_rechecked_before_writing(self):
        order=[self.body.index(needle) for needle in ("TryGetCanonicalReadStamp(ReviewedSource)",
            "Projection.Presentation.OutfitStateJson","Store->BeginTransaction(",
            "TryGetActiveTransactionReadStamp(LockedSource)","TryReadManifestationManagementMetadata(",
            "Runtime.SetPresentation(","Store->CommitTransaction(")]
        self.assertEqual(order,sorted(order))


if __name__=="__main__":
    unittest.main()
