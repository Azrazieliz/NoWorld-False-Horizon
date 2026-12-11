from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Characters/OGCharacterConstitution.cpp"


class ConstitutionHigherOrderChronologyTests(unittest.TestCase):
    def test_scoped_constitution_does_not_mix_unlock_and_current_expression(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        state = cpp.split("case EOGConstitutionConditionKind::Transcendence:", 1)[1]
        grade, state = state.split("case EOGConstitutionConditionKind::WorldFantasm:", 1)
        fantasm, state = state.split("case EOGConstitutionConditionKind::WorldManifestation:", 1)
        world = state.split("case EOGConstitutionConditionKind::EntityState:", 1)[0]
        self.assertIn("P.Transcendence.BreakthroughWorldTick>AsOfWorldTick.GetValue()) break", grade)
        self.assertIn("P.WorldFantasm.UnlockedWorldTick>Tick) break", fantasm)
        self.assertIn("!C.SecondaryId.IsEmpty() && P.WorldFantasm.UpdatedWorldTick>Tick", fantasm)
        self.assertIn("P.WorldManifestation.UnlockedWorldTick>Tick) break", world)
        self.assertLess(world.index("P.WorldManifestation.UpdatedWorldTick>Tick"),
                        world.index("Match=P.WorldManifestation.ExpressionProfileId"))
