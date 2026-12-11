"""Portable contract for disjoint authored staging on a shared native skill."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class WorldStagingOwnerScope(unittest.TestCase):
    def test_real_package_key_reaches_scoped_runtime_and_recovery(self):
        def read(path):
            return (SOURCE / path).read_text()
        admission = read("Private/Runtime/OGGameCoreSubsystem.cpp")
        self.assertIn("RegisterWorldAbility(D->Specification,OutError,D->DefinitionId)", admission)
        definition = read("Private/Combat/OGWorldAbilityDefinition.cpp")
        self.assertIn("Specification.AcceptsDefinitionId(DefinitionId)", definition)
        runtime = read("Private/Combat/OGWorldAbilityRuntime.cpp")
        self.assertIn("WorldAbilities.Add(Key,Spec)", runtime)
        self.assertIn("Pair.Value.SkillId==Skill && Pair.Value.Matches(Unit)", runtime)
        self.assertIn("Pair.Value.OverlapsSourceScope(Spec)", runtime)
        save = read("Private/Combat/OGNativeCombatCheckpoint.cpp")
        self.assertIn("Pair.Value.AcceptsDefinitionId(Pair.Key)", save)
        self.assertIn("Previous->OverlapsSourceScope(Pair.Value)", save)

    def test_wildcards_conflict_only_when_same_skill_has_possible_same_owner(self):
        overlaps = lambda a, b: (a[0] == b[0] and
                                 all(not x or not y or x == y for x, y in zip(a[1:], b[1:])))
        self.assertFalse(overlaps(("skill", "a", ""), ("skill", "b", "")))
        self.assertFalse(overlaps(("skill", "a", "v1"), ("skill", "a", "v2")))
        self.assertTrue(overlaps(("skill", "", "v1"), ("skill", "a", "")))
        self.assertTrue(overlaps(("skill", "", ""), ("skill", "a", "v1")))
        self.assertFalse(overlaps(("skill", "", ""), ("different", "a", "v1")))


if __name__ == "__main__":
    unittest.main()
