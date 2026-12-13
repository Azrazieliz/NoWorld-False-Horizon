"""Portable checkpoint source wiring for exact native effect recovery."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"

class NativeEffectRecoveryCauseTests(unittest.TestCase):
    def test_active_effect_requires_actual_source_owned_application(self):
        codec = (SRC / "OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("ResolveEffectAbility(B,E.SourceUnitId,E.SourceSkillId,E.SourceVersionId,E.SourceAbilityKey)", codec)
        self.assertIn("if (Key.IsEmpty() && Version.IsEmpty()) return B.FindNativeAbility(*Owner,Skill)", codec)
        self.assertIn("B.NativeAbilities.Find(Key)", codec)
        self.assertIn("Definition->MatchesSource(Owner->IdentityId,Version)", codec)
        self.assertIn("Op.IsEffectApplication() && Op.Id==E.EffectId", codec)
        self.assertIn("Op.SourceEffectId==E.CompositionParentEffectId", codec)
        self.assertIn("!Op.bToSource || E.SourceUnitId==Target.UnitEntityId", codec)

    def test_retained_witness_matches_latest_source_without_fabricating_trimmed_evidence(self):
        codec = (SRC / "OGNativeCombatCheckpoint.cpp").read_text()
        self.assertIn("LatestApplications.Add(FOGEntityId(Instance),FEffectApplicationWitness", codec)
        self.assertIn("Witness->EffectId!=E.EffectId || Entry->SourceUnitId!=E.SourceUnitId || Entry->SkillId!=E.SourceSkillId", codec)
        self.assertIn("Entry->TargetUnitId!=Target.UnitEntityId) return false", codec)
        self.assertIn("MatchesEffectApplicationSource", codec)
        self.assertIn("return bHistoryTrimmed;", codec)
        self.assertIn("Version>=ExactEffectClockVersion && !HasExactEffectCause", codec)

if __name__ == "__main__":
    unittest.main()
