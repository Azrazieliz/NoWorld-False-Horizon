"""Portable contract for feasible exact-item reservation, not recipe row order."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp").read_text()


class ObjectInputConstrainedReservation(unittest.TestCase):
    def test_retained_tools_reserve_before_spend_and_use_retain_only_stock_first(self):
        src = SOURCE.split("TMap<FOGEntityId,int64> ReservedUnits;", 1)[1]
        self.assertIn("for (const bool bRetainingPass : {true,false})", src)
        self.assertIn("bRetainingPass!=(Input.Disposition==EOGObjectInputDisposition::Retain)", src)
        sort = src.split("Matches.Sort(", 1)[1]
        self.assertLess(sort.index("AEquipped!=BEquipped"), sort.index("C.SelectedItemId"))

    def test_selected_consumable_stays_available_without_discarding_extra_units(self):
        src = SOURCE.split("TMap<FOGEntityId,int64> ReservedUnits;", 1)[1]
        self.assertIn("D.Kind==EOGObjectActionKind::Use && !SelectedUsed", src)
        self.assertIn("!bSelectedConsumption", src)
        self.assertIn("Placement.Amount-Reserved-ReservedForSelected", src)
        self.assertIn("Reserved+=Count", src)
