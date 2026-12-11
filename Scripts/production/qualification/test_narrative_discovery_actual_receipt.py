"""Portable contract: a Codex receipt cannot attest an ungranted excerpt."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class NarrativeDiscoveryActualReceipt(unittest.TestCase):
    def test_exact_fingerprint_matches_only_actual_discovery_changes(self):
        src = (ROOT / "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text(
            encoding="utf-8"
        )
        apply = src.split("bool FOGNarrativeService::Apply(", 1)[1]
        apply = apply.split("\nbool FOGNarrativeService::", 1)[0]
        self.assertIn("ReviewDiscoveryUpdate(Store,C.RulerId,Discovery,Tick,bUpdate,PreviousFact,Error)", apply)
        self.assertIn("if (bUpdate) EffectiveDiscoveries.Add(Discovery);", apply)
        self.assertEqual(apply.count("for (const auto& Discovery : Effects->Discoveries)"), 1)
        self.assertIn("for (const auto& Discovery : EffectiveDiscoveries)", apply)
        self.assertIn("RecordDiscoveries(Store,EffectiveDiscoveries", apply)
        self.assertLess(apply.index("Store.AppendWorldEvent(Event,Error)"),
                        apply.index("RecordDiscoveries(Store,EffectiveDiscoveries"))
