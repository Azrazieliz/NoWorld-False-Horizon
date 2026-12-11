"""Portable call-path evidence for interaction definition discovery/selection ownership."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Interaction/OGFoundationInteractionHost.cpp"


class InteractionDefinitionPublishedDiscovery(unittest.TestCase):
    def test_graph_discovery_display_and_selection_check_the_existing_consumer_lease(self):
        src=SOURCE.read_text()
        discover=src.split("for (auto* Definition:Definitions)",1)[1]
        rows=src.split("::GetRows(",1)[1].split("::ActivateRow(",1)[0]
        choose=src.split('if (Key.StartsWith(TEXT("definition.")))',1)[1]
        for body,read in ((discover,"Definition->BuildGraph"),(rows,"Definition->DisplayName"),
                          (choose,"Definition->Description")):
            self.assertLess(body.index("AcquireInteractionDefinitionSource("),body.index(read))
        self.assertIn("bSelectedSourceReady",rows)

    def test_begin_uses_same_authority_and_keeps_real_active_consumer(self):
        src=SOURCE.read_text()
        helper=src.split("AcquireInteractionDefinitionSource(",1)[1].split("ValidateUniqueAuthoredBodies(",1)[0]
        self.assertIn("AcquireAssetConsumer(Definition,Host,Error,true)",helper)
        self.assertIn("ForBase(Host,FSoftObjectPath(Definition),Error)",helper)
        begin=src.split("::BeginContext(",1)[1].split("::GetAcceptedContextEvent(",1)[0]
        self.assertLess(begin.index("AcquireInteractionDefinitionSource("),begin.index("Definition->BuildGraph"))
        self.assertIn("ActiveDefinitionConsumer = MoveTemp(DefinitionConsumer)",begin)


if __name__ == "__main__":
    unittest.main()
