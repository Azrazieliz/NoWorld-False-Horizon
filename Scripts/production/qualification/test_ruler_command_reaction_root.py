"""Portable contract: a committed command has one authored reaction budget."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat"


class RulerCommandReactionRoot(unittest.TestCase):
    def test_one_map_spans_effect_and_succession_reactions(self):
        source = (SOURCE / "OGRulerTurnCommand.cpp").read_text()
        roots = source.split("Log.Append(MoveTemp(Event));", 1)[1]
        first = roots.index("ResolveNativeReactions(Error,&RootActivations)")
        second = roots.index("ResolveNativeReactions(Error,&RootActivations)", first + 1)
        self.assertLess(roots.index("TMap<FString,int32> RootActivations;"), first)
        self.assertLess(first, roots.index("ResolvePendingReplacementsMutating(Error)"))
        self.assertLess(roots.index("ResolvePendingReplacementsMutating(Error)"), second)
        self.assertLess(second, roots.index("State.RulerCommandUses.Add"))

    def test_existing_authored_budget_and_world_contract(self):
        reactions = (SOURCE / "OGTurnBattleNativePassives.cpp").read_text()
        self.assertIn("Activations.FindRef(Trigger)>=Registered.Rule.MaximumActivationsPerRoot", reactions)
        self.assertIn("RootActivations?*RootActivations:NativeRootActivationBudget?*NativeRootActivationBudget:LocalActivations", reactions)


if __name__ == "__main__":
    unittest.main()
