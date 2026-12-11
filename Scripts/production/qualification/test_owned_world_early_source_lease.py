"""Portable call-path check for Package ownership before owned pawn loads."""
from pathlib import Path
import unittest

PRIVATE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class OwnedWorldEarlySourceLeaseTests(unittest.TestCase):
    def test_exact_package_lease_spans_owned_world_class_loading_into_the_actor(self):
        session = (PRIVATE / "Runtime/OGGate12RulerSessionSubsystem.cpp").read_text().split(
            "::ResolveSelectedOwnedWorldPawn(", 1)[1].split("::EnterWorld(", 1)[0]
        self.assertIn("TUniquePtr<FOGDefinitionConsumerLease>& OutLease", session)
        self.assertLess(session.index("Lease->ValidateAsset(ClassPath"), session.index("LoadSynchronous()"))
        self.assertIn("OutLease=MoveTemp(Lease);", session)
        self.assertIn("Lease=FOGDefinitionConsumerLease::ForBase", session)
        before, after = session.split("ApprovedClass.LoadSynchronous()", 1)
        self.assertIn("const auto ApprovedClass=Assets->ApprovedWorldPlayableClass;", before)
        self.assertNotIn("Assets->", after)
        self.assertLess(after.index("Library->GetRevision()!=VisualRevision"), after.index("OutWorldClass = PawnClass"))
        self.assertLess(after.index("Lease->ValidateAsset(ClassPath"), after.index("OutWorldClass = PawnClass"))
        self.assertIn("SelectedManifestationId!=Owned.ManifestationId", after)
        hud = (PRIVATE / "World/OGStartingRegionPresentation.cpp").read_text().split(
            "Catalog, Class, VersionId, BodyLease, Error", 1)[1]
        self.assertIn("RetainOwnedWorldVisualLease(MoveTemp(BodyLease))", hud)
        self.assertNotIn("AcquireConsumer(", hud.split("RetainOwnedWorldVisualLease", 1)[0])


class OwnedWorldHandoffCustodyTests(unittest.TestCase):
    def test_exact_request_and_live_deployment_are_rechecked_at_possession(self):
        root = Path(__file__).resolve().parents[3]
        source = (root / "Source/OfflineGame/Private/World/OGStartingRegionPresentation.cpp").read_text(
            encoding="utf-8")
        handoff = source.split("const FOGEntityId RequestedRuler", 1)[1].split(
            "Replacement->RefreshR1ExplorationAfterPossession();", 1)[0]
        self.assertIn("Session->SelectedManifestationId != RequestedCopy", handoff)
        self.assertIn("Binding->MatchesOwnedCombatBody(RequestedRuler, RequestedCopy, VersionId)", handoff)
        self.assertIn("ReadSelectableWorldManifestation(", handoff)
        self.assertIn("Current.ActiveVersionId == VersionId", handoff)
        self.assertLess(handoff.index("FlushR1ExplorationBeforePossession("),
                        handoff.index("if (!StillOwnsHandoff()"))
        before, after = handoff.split("PlayerOwner->Possess(Replacement);", 1)
        self.assertIn("!StillOwnsHandoff()", before)
        self.assertIn("!StillOwnsHandoff()", after)
        self.assertIn("PlayerOwner->Possess(Previous);", after)


if __name__ == "__main__":
    unittest.main()
