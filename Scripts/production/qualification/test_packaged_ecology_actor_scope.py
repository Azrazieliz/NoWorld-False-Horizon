"""Portable authority contract for the physical Location of a packaged ecology actor."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class PackagedEcologyActorScopeTests(unittest.TestCase):
    def test_actor_proof_joins_streamed_instance_to_live_canonical_location(self):
        src = (ROOT / "OGPackagedWorldSubsystem.cpp").read_text(encoding="utf-8")
        proof = src.split("::OwnsReadyActor(", 1)[1].split("::ReleaseRegion(", 1)[0]
        self.assertIn("const FOGEntityId& ExpectedLocation", proof)
        self.assertIn("Actor->GetLevel()!=StreamingLevel->GetLoadedLevel()", proof)
        self.assertIn("Store->TryReadLocation(Cursor", proof)
        self.assertIn("if (Cursor==LocationId) return true;", proof)
        self.assertIn("Cursor=Location.ParentLocationId;", proof)
        self.assertIn("Seen.Contains(Cursor)", proof)
        self.assertIn("!Location.bPhysicallyAccessible", proof)

    def test_hit_reward_and_residency_share_exact_admitted_site_binding(self):
        src = (ROOT / "OGPackagedEcologySource.cpp").read_text(encoding="utf-8")
        canonical = src.split("::ReadCanonicalBinding(", 1)[1].split("::ReadBinding(", 1)[0]
        bind = src.split("::ReadBinding(", 1)[1].split("::ResolveEcologyHit(", 1)[0]
        self.assertIn("OwnsReadyActor(Actor,ExpectedLocation)", src)
        self.assertIn("Rule->ReadExactSite(*Core->GetWorldStore(),SourceIdentity.ToString(),Core->GetCanonicalWorldTick(),Location,Error)", canonical)
        self.assertIn("!HasAdmittedBinding(Location)", canonical)
        self.assertIn("IsAdmittedSourceActor(this,Location)", src)
        self.assertIn("Authority->OwnsRealizedEcologySource(Ecology,ExpectedLocation)", src)
        self.assertIn("ReadCanonicalBinding(Error,OutLocation)", bind)
        self.assertIn("Rule->SourceMesh.ToSoftObjectPath()!=FSoftObjectPath(SourceMesh->GetStaticMesh())", bind)
        for method in ("ResolveEcologyHit", "CommitEcologyHarvest"):
            body = src.split(f"::{method}(", 1)[1].split("AOGPackagedEcologySource::", 1)[0]
            self.assertIn("ReadBinding(Error,&Location)", body)
            self.assertLess(body.index("!IsInGameThread()"), body.index("GetWorld()"))
        refresh = src.split("void AOGPackagedEcologySource::RefreshCanonicalPresence()", 1)[1]
        self.assertIn("ReadCanonicalBinding(Error,&Location)", refresh)
        self.assertIn("Available && ReadBinding(Error)", refresh)
        self.assertIn("Projection->OwnsEcologySource(SourceIdentity,HarvestDefinitionId,Location)", refresh)
        self.assertIn("SetActorEnableCollision(Ready && (!Available || bContactReady))", refresh)
        self.assertIn("SetActorEnableCollision(bContactReady)", refresh)
        self.assertIn("Available && !bContactReady && !Projection", refresh)


if __name__ == "__main__":
    unittest.main()
