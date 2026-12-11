"""Portable wiring for native effect application evidence, not native execution."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"

class NativeEffectApplicationProvenanceTests(unittest.TestCase):
    def test_application_records_actual_action_operation_and_net_delta(self):
        effect = (SRC / "Combat/OGTurnBattleNativeEffects.cpp").read_text()
        self.assertIn("const int32 PriorStacks=New?0:Existing->Stacks;", effect)
        self.assertIn("&Action.ActionId,OperationIndex,Op.Stacks,PriorStacks", effect)
        self.assertIn('TEXT("net_stack_delta"),Instance.Stacks-PriorStacks', effect)
        self.assertIn('TEXT("requested_stacks"),RequestedStacks', effect)

    def test_canonical_evidence_is_attached_before_parent_append_in_all_roots(self):
        runtime = SRC / "Runtime"
        helper = (runtime / "OGGameCoreCombatOperations.cpp").read_text()
        self.assertIn("Log.Sequence<FirstSequence", helper)
        self.assertIn("EOGCombatLogEventType::EffectApplied", helper)
        self.assertIn('TEXT("native_effect_applications")', helper)
        self.assertIn('LexToString(Log.Sequence)', helper)
        for file in ("OGGameCoreSubsystem.cpp", "OGGameCoreWorldCombat.cpp", "OGGameCoreRulerTurnCommands.cpp"):
            with self.subTest(file=file):
                source = (runtime / file).read_text()
                slices = source.split("AttachCanonicalCombatEvidence(")[1:]
                self.assertTrue(slices)
                for section in slices:
                    self.assertLess(section.index("AppendWorldEvent"), section.index("CommitTransaction"))

if __name__ == "__main__":
    unittest.main()
