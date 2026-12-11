"""Portable contract: compare exact mutable loadout evidence at both command boundaries."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class TurnLoadoutBoundaryProof(unittest.TestCase):
    def test_build_witness_includes_existing_mechanical_sources_not_previous_combat_stats(self):
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        capture = journal.split("::CaptureTurnOpeningSetupReferences(", 1)[1].split("bool SameSetupObjects", 1)[0]
        self.assertIn("noworld.turn_opening_setup_references.v2", capture)
        for expected in ("Unit->SkillSet.ActiveSkills", "Unit->SkillSet.PassiveSkills",
                         "Unit->SkillSet.GetUltimateSkills()", "Unit->RankProjection.RankId",
                         "Item.DurabilityStateJson", "Item.EvolutionStateJson", "Binding.StateJson",
                         "Store.ListItemModifiers", "Modifier.StateJson"):
            self.assertIn(expected, capture)
        self.assertNotIn("Unit->Stats", capture)

    def test_mutation_must_keep_opening_setup_before_and_after_without_granting_autoclear(self):
        cpp = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        body = cpp.split("::ApplyOwnedTurnActionTransaction(", 1)[1]
        before = body.index("MatchesSavedTurnOpeningSetupReferences")
        execute = body.index("Candidate.ApplyResolvedAction(")
        post = body.index("CaptureTurnOpeningSetupReferences(*WorldStore,Candidate.GetState()")
        event = body.index("BuildResolvedActionEvent", post)
        self.assertLess(before, execute)
        self.assertLess(execute, post)
        self.assertLess(post, event)
        self.assertNotIn("trusted_auto_clear", body[:event])


if __name__ == "__main__":
    unittest.main()
