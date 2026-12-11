from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Characters/OGCharacterConstitution.cpp"


class ConstitutionClassChronologyTests(unittest.TestCase):
    def test_scoped_class_separates_durable_recognition_from_mutable_expression(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        branch = cpp.split("case EOGConstitutionConditionKind::Class:", 1)[1]
        branch = branch.split("case EOGConstitutionConditionKind::Skill:", 1)[0]
        self.assertIn("AsOfWorldTick.GetValue()", branch)
        self.assertIn("Class->RecognizedWorldTick>Tick) break", branch)
        self.assertIn("!C.State.IsNone() && Class->UpdatedWorldTick>Tick", branch)
        self.assertLess(branch.index("Class->UpdatedWorldTick>Tick"), branch.index("Match=C.State.IsNone()"))
        self.assertIn("Matches,Error,SkillObserver,AsOfWorldTick", cpp)
