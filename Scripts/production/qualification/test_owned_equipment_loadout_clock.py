"""Portable source contract for causal body-specific equipment projection."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class OwnedEquipmentLoadoutClock(unittest.TestCase):
    def test_preview_includes_current_body_full_equipment_and_earned_stats(self):
        src = (ROOT / "World/OGOwnedEquipmentService.cpp").read_text()
        review = src.split("bool FOGOwnedEquipmentService::Preview(", 1)[1].split(
            "bool FOGOwnedEquipmentService::Apply(", 1)[0]
        for marker in ("Out.Target.AcquisitionWorldTick>AsOfWorldTick.GetValue()",
                       "CanUseItemAt(Out.Item)", "CanUseItemAt(Out.PreviousItem)", "CanUseItemAt(BoundItem)",
                       "Earned.UpdatedWorldTick>AsOfWorldTick.GetValue()"):
            self.assertIn(marker, review)
        self.assertIn("ReadAvailableAt(Item,AsOfWorldTick.GetValue()", review)
        self.assertIn("Catalog, Fresh, Error, TOptional<int64>(Tick))", src)

    def test_quote_checks_exact_body_type_and_version_before_authored_slot(self):
        src = (ROOT / "World/OGOwnedEquipmentService.cpp").read_text()
        target, review = src.split("bool FOGOwnedEquipmentService::ReadTarget(", 1)[1].split(
            "bool FOGOwnedEquipmentService::Preview(", 1)
        self.assertIn("Store.TryReadEntity(Manifestation,bFound,Kind,EntityState,Revision,Error)", target)
        self.assertIn('Kind!=TEXT("character_manifestation")', target)
        self.assertLess(review.index("ValidateCurrentVersionAt("), review.index("Catalog.Slots.FindByPredicate("))

    def test_native_stats_projection_uses_same_world_tick(self):
        src = (ROOT / "Runtime/OGGate12RulerSessionInventory.cpp").read_text()
        self.assertIn("TOptional<int64>(ReviewWorldTick)))", src)
        self.assertIn("PreviewStats(Out, Resolved, Catalog, Out, StatsError,TOptional<int64>(ReviewWorldTick))", src)
        self.assertIn("Store->TryGetCanonicalReadStamp(After) && After==Before", src)
        self.assertIn("Core->GetCanonicalWorldTick()==ReviewWorldTick", src)
        self.assertIn("return ReviewStillCurrent() || StaleReview()", src)
        service = (ROOT / "World/OGOwnedEquipmentService.cpp").read_text()
        totals = service.split("bool FOGOwnedEquipmentService::PreviewStats(", 1)[1]
        self.assertIn("Fresh, Error,AsOfWorldTick", totals)
        self.assertIn("Development.ProjectCombatUnit(Before, Error,AsOfWorldTick)", totals)
        self.assertIn("Development.ProjectCombatUnit(After, Error,AsOfWorldTick)", totals)
        self.assertLess(src.index("if (!Out.bLoadoutChronologyEstablished)"), src.index("if (!ResolveInventoryStats(GetWorld(), Out"))
