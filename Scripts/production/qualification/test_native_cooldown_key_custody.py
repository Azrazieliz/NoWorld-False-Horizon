"""Portable shared Turn/World cooldown owner and exact clock envelope contract."""
from pathlib import Path
import unittest


class NativeCooldownKeyCustody(unittest.TestCase):
    def test_existing_recovery_binds_the_original_unit_and_skill_writers(self):
        src = (Path(__file__).resolve().parents[3] /
               "Source/OfflineGame/Private/Combat/OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn('Key.Split(TEXT("|"),&OwnerText,&SkillText)', src)
        self.assertIn("UnitId.ToString()!=OwnerText", src)
        self.assertIn("!B.FindUnit(UnitId)", src)
        self.assertIn("Ability.SkillId==Skill", src)
        self.assertIn("Spec.SkillId==Skill", src)
        self.assertIn("Deadline-Completed<=static_cast<int64>(Ability.CooldownOwnerActions)+1", src)
        self.assertIn("Deadline-Spec.CooldownMilliseconds<=B.State.WorldElapsedMilliseconds", src)
        self.assertIn("HasAdmittedCooldownOwner(B,Pair.Key,Pair.Value,false)", src)
        self.assertIn("HasAdmittedCooldownOwner(B,Pair.Key,Pair.Value,true)", src)

    def test_reference_exact_bounds_at_clock_endpoints(self):
        max_i64 = (1 << 63) - 1
        turn = lambda done, ready, cooldown: ready > 0 and cooldown > 0 and (
            ready <= done or ready - done <= cooldown + 1)
        world = lambda now, ready, cooldown: cooldown <= ready and ready - cooldown <= now
        self.assertTrue(turn(max_i64 - 2, max_i64, 1))
        self.assertFalse(turn(max_i64 - 3, max_i64, 1))
        self.assertFalse(turn(max_i64, max_i64, 0))
        self.assertTrue(world(max_i64 - 1, max_i64, 1))
        self.assertFalse(world(max_i64 - 2, max_i64, 1))
        self.assertTrue(world(0, 0, 0))
        self.assertFalse(world(5, 1, 2))


if __name__ == "__main__":
    unittest.main()
