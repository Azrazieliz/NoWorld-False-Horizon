"""Portable contract: practice selects an actually usable canonical tool."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class PracticeToolUsability(unittest.TestCase):
    def test_broken_practice_tool_does_not_displace_a_usable_candidate(self):
        src = (ROOT / "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp").read_text(
            encoding="utf-8"
        )
        selection = src.split("const bool PracticeTool=", 1)[1].split("Matches.Sort", 1)[0]
        self.assertIn("if (PracticeTool &&", selection)
        self.assertIn("if (PracticeTool || CraftTool)", selection)
        self.assertIn("FOGItemDurabilityState::Read(Item.DurabilityStateJson,Durability,Error)", selection)
        self.assertLess(selection.index("if (!Durability.IsUsable()) continue;"),
                        selection.index("Matches.Add(&Item);"))
