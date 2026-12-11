"""Portable call-path checks for sole World custody of local Ruler setup."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class RulerLiveWorldEntry(unittest.TestCase):
    def test_ready_in_memory_state_is_not_a_substitute_for_world_file(self):
        src = (SOURCE / "Persistence/OGOpeningResumeValidation.cpp").read_text()
        entry = src.split("bool CanEnterRuler(", 1)[1].split("bool HasReadableWorld(", 1)[0]
        self.assertIn("return bCoreReady && bWorldFilePresent && bReadableWorld;", entry)

    def test_direct_creation_passes_same_live_store_preflight(self):
        src = (SOURCE / "Runtime/OGGate12RulerSessionSubsystem.cpp").read_text()
        create = src.split("::CreateLocalRuler(", 1)[1].split("::HandleCanonicalRuntimeReleasing(", 1)[0]
        self.assertLess(create.index("ResolveStore("), create.index("HasLiveReadableWorld("))
        self.assertLess(create.index("HasLiveReadableWorld("), create.index("FOGGate12LocalRulerBootstrap::Create("))
        self.assertIn("return false;", create[create.index("HasLiveReadableWorld("):create.index("FOGGate12LocalRulerBootstrap::Create(")])
