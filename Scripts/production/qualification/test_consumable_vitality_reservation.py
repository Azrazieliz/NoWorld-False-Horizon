"""Portable source contract for independent inventory healing."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class ConsumableVitalityReservation(unittest.TestCase):
    def test_inventory_commit_cannot_override_any_open_encounter(self):
        src = (ROOT / "Combat/OGCombatVitalityService.cpp").read_text(encoding="utf-8")
        commit = src.split("bool FOGCombatVitalityService::CommitConsumableRestoration(", 1)[1]
        commit = commit.split("bool FOGCombatVitalityService::ResolveOwnedMaximum(", 1)[0]
        self.assertIn("ReadCommittedEncounterReservation(Store,Saved,EncounterOwner", commit)
        self.assertIn("if (EncounterOwner.IsValid())", commit)
        self.assertLess(commit.index("if (EncounterOwner.IsValid())"), commit.index("Saved.CurrentHp=After"))

    def test_quote_rejects_an_hp_receipt_from_after_the_action_tick(self):
        src = (ROOT / "Objects/OGObjectActionService.cpp").read_text(encoding="utf-8")
        preview = src.split("bool FOGObjectActionService::Preview(", 1)[1]
        preview = preview.split("bool FOGObjectActionService::Apply(", 1)[0]
        self.assertLess(preview.index("Saved.WorldTick>Tick"), preview.index("Out.bRestoresHealth=true"))
