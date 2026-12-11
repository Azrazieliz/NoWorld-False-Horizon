"""Portable contract for joining known crafting to its established Codex evidence."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NativeCraftConfirmedRecipe(unittest.TestCase):
    def test_asset_rule_is_exact_and_old_recipe_fingerprints_are_unchanged(self):
        src = (ROOT / "Private/Objects/OGObjectActionDefinition.cpp").read_text()
        self.assertIn("Kind!=EOGObjectActionKind::Craft || !OGNarrative::IsNarrativeDiscoveryId(RequiredRecipeDiscoveryId)", src)
        fingerprint = src.split("FString UOGObjectActionDefinition::Fingerprint()", 1)[1]
        self.assertIn('if (!RequiredRecipeDiscoveryId.IsEmpty())', fingerprint)
        self.assertIn('AppendObjectDefinitionPart(S,RequiredRecipeDiscoveryId.ToString())', fingerprint)

    def test_owned_proven_recipe_is_recomputed_before_effects_and_retained_in_receipt(self):
        src = (ROOT / "Private/Objects/OGObjectActionService.cpp").read_text()
        preview = src.split("bool FOGObjectActionService::Preview(", 1)[1].split("bool FOGObjectActionService::Apply(", 1)[0]
        self.assertIn("ReadDiscoveryFact(Store,C.RulerId,D.RequiredRecipeDiscoveryId", preview)
        self.assertIn('Fact.BeliefState!=TEXT("confirmed")', preview)
        self.assertIn("Fact.UpdatedWorldTick>Tick", preview)
        apply = src.split("bool FOGObjectActionService::ApplyImpl(", 1)[1]
        self.assertLess(apply.index("Preview(D,Reviewed.Context,Tick,Fresh,Error)"), apply.index("Store.SetResourceBalance"))
        self.assertIn('Receipt->SetStringField(TEXT("recipe_knowledge_source_event_id"),Fresh.RecipeKnowledgeSourceEventId.ToString())', apply)
