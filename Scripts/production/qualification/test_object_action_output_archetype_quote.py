"""Portable contract for exact installed production results across review and commit."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp").read_text()


class ObjectActionOutputArchetypeQuote(unittest.TestCase):
    def test_preview_quotes_exact_owner_and_each_creation_input(self):
        quote = SOURCE.split("bool FOGObjectActionService::Preview(", 1)[1].split(
            "bool FOGObjectActionService::Apply(", 1)[0]
        self.assertIn("ResolveObject(Output.ObjectId,Error)", quote)
        self.assertIn("Archetype.OwnerEntityId=Party(C,Output.To)", quote)
        self.assertIn("Archetype.CurrentRankId=Spec->InitialRankId", quote)
        self.assertIn("Archetype.QualityId=Spec->InitialQualityId", quote)
        self.assertIn("Archetype.DurabilityStateJson=Spec->InitialDurabilityJson", quote)
        self.assertIn("Archetype.EvolutionStateJson=Spec->InitialEvolutionJson", quote)
        self.assertIn("Archetype.DurabilityStateJson,Archetype.EvolutionStateJson}) AppendObjectServicePart(Quote,Value)", quote)

    def test_commit_materializes_current_verified_snapshot_not_another_resolution(self):
        apply = SOURCE.split("bool FOGObjectActionService::ApplyImpl(", 1)[1]
        outputs = apply.split("    int32 Ordinal=0;\n    for (int32 OutputIndex", 1)[1].split("    FString OfferPublication;", 1)[0]
        self.assertIn("FOGItemInstanceRecord Item=Fresh.OutputArchetypes[OutputIndex]", outputs)
        self.assertNotIn("ResolveObject(", outputs)
        self.assertLess(apply.index("Fresh.ConfirmationToken!=Reviewed.ConfirmationToken"), apply.index("Store.SetResourceBalance"))
