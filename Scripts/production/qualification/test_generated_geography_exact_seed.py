"""Portable call-path checks of the optional procedural geography source."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Source/OfflineGame/Private/World/OGStartingRegionPresentation.cpp"
)


class GeneratedGeographyExactSeed(unittest.TestCase):
    def test_preview_fallback_never_persists_canonical_geography(self):
        src = SOURCE.read_text()
        start = src.split("void AOGStartingRegionGenerator::BeginPlay()", 1)[1]
        start = start.split("void AOGStartingRegionGenerator::EndPlay", 1)[0]
        self.assertIn("bCanonicalSeed = ResolveCanonicalSeed(Seed)", start)
        self.assertIn("if (bCanonicalSeed)\n        PersistCanonicalLocations(Seed);", start)
        self.assertIn("GenerateRegion(Seed)", start)

    def test_only_exact_typed_saved_seed_can_authorize_geography(self):
        src = SOURCE.read_text()
        seed = src.split("::ResolveCanonicalSeed(", 1)[1].split("::PersistCanonicalLocations(", 1)[0]
        self.assertIn('Kind == FName(TEXT("world_region_generation"))', seed)
        self.assertIn("SeedNumber >= 1.0", seed)
        self.assertIn("SeedNumber <= MAX_int32", seed)
        self.assertIn("FMath::TruncToDouble(SeedNumber) == SeedNumber", seed)
        self.assertIn("VersionNumber == GeneratorVersion", seed)
        self.assertNotIn("RoundToInt(VersionNumber)", seed)
