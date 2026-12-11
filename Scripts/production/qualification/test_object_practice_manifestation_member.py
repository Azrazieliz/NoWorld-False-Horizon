"""Portable check of the exact native Manifestation tick member."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class ObjectPracticeManifestationMember(unittest.TestCase):
    def test_practice_reads_the_declared_manifestation_tick(self):
        src = (ROOT / "Private/Objects/OGObjectActionService.cpp").read_text(encoding="utf-8")
        native = (ROOT / "Public/Characters/OGCharacterDefinitions.h").read_text(encoding="utf-8")
        self.assertIn("int64 AcquisitionWorldTick", native)
        self.assertIn("Copy.AcquisitionWorldTick>Tick", src)
        self.assertNotIn("Copy.AcquiredWorldTick", src)
