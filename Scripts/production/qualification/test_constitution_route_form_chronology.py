from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Characters/OGCharacterConstitution.cpp"


class ConstitutionRouteFormChronologyTests(unittest.TestCase):
    def test_scoped_form_and_route_use_existing_exact_clocks(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        form = cpp.split("case EOGConstitutionConditionKind::Form:", 1)[1]
        form = form.split("case EOGConstitutionConditionKind::Equipment:", 1)[0]
        self.assertIn("Form->UnlockedWorldTick<0", form)
        self.assertLess(form.index("Form->UnlockedWorldTick>AsOfWorldTick.GetValue()) break"),
                        form.index("Match=Form->State==C.State"))
        route = cpp.split("case EOGConstitutionConditionKind::RouteNode:", 1)[1]
        route = route.split("case EOGConstitutionConditionKind::Transcendence:", 1)[0]
        self.assertIn("Node->bHasEnteredWorldTick && Node->EnteredWorldTick>Tick", route)
        self.assertIn("Node->bHasCompletedWorldTick && Node->CompletedWorldTick>Tick", route)
        self.assertLess(route.index("return Fail(Error"), route.index("Match=Node->State==C.State"))
        self.assertIn("Matches,Error,SkillObserver,AsOfWorldTick", cpp)
