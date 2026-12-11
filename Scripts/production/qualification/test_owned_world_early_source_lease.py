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
        hud = (PRIVATE / "World/OGStartingRegionPresentation.cpp").read_text().split(
            "Catalog, Class, VersionId, BodyLease, Error", 1)[1]
        self.assertIn("RetainOwnedWorldVisualLease(MoveTemp(BodyLease))", hud)
        self.assertNotIn("AcquireConsumer(", hud.split("RetainOwnedWorldVisualLease", 1)[0])


if __name__ == "__main__":
    unittest.main()
