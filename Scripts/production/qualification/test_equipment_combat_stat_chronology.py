from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Combat/OGCanonicalCombatOperations.cpp"


class EquipmentCombatStatChronologyTests(unittest.TestCase):
    def test_exact_action_tick_qualifies_all_slots_before_and_after_damage(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        project, apply = cpp.split("bool ProjectEquipment(", 1)[1].split("bool ApplyEquipment(", 1)
        self.assertIn("Store.ListEquipmentBindings(Copy.ManifestationId,Bindings,Error)", project)
        self.assertIn("for (const auto& Binding:Bindings)", project)
        self.assertLess(project.index("ReadAvailableAt(Item,Tick,Available,Error)"),
                        project.index("if (!Available)"))
        self.assertLess(project.index("if (!Available)"), project.index(".ProjectCombatUnit(Unit,Catalog,Error)"))
        self.assertIn("Copy.AcquisitionWorldTick>Tick", apply)
        self.assertIn("Copy.ManifestationId!=Target.UnitEntityId", apply)
        self.assertLess(apply.index("ValidateCurrentVersionAt(Store,Copy,Tick,Error)"), apply.index("ProjectEquipment(Store,Catalog,Copy,Before,Tick,Error)"))
        self.assertIn("Runtime.DamageEquipment(Context,Item,Amount,Event,At,Failure)", cpp)
        self.assertIn("Runtime.RestoreEquipment(Context,Item,Amount,Event,At,Failure)", cpp)
        self.assertLess(apply.index("ProjectEquipment(Store,Catalog,Copy,Before,Tick,Error)"),
                        apply.index("!MutateDurability(Target.UnitEntityId,Item.ItemId,Op.CanonicalMagnitudeBps,Restore,EventId,Tick,Error)"))
        self.assertGreater(apply.index("ProjectEquipment(Store,Catalog,Copy,Candidate,Tick,Error)"),
                           apply.index("!MutateDurability(Target.UnitEntityId,Item.ItemId,Op.CanonicalMagnitudeBps,Restore,EventId,Tick,Error)"))
