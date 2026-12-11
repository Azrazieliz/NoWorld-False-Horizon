from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Characters/OGCharacterConstitution.cpp"


class ConstitutionEquipmentChronologyTests(unittest.TestCase):
    def test_scoped_constitution_uses_exact_physical_stock_at_action_tick(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        equipment = cpp.split("case EOGConstitutionConditionKind::Equipment:", 1)[1]
        equipment = equipment.split("case EOGConstitutionConditionKind::EffectiveRank:", 1)[0]
        self.assertIn("R.bBroken || R.Item.DefinitionId!=C.Id", equipment)
        self.assertLess(equipment.index("ReadAvailableAt(R.Item,AsOfWorldTick.GetValue(),Available,Error)"),
                        equipment.index("Match |= Available"))
        self.assertIn("Matches,Error,SkillObserver,AsOfWorldTick", cpp)
        self.assertIn("AsOfWorldTick.IsSet()?&Observer:nullptr,AsOfWorldTick", cpp)
