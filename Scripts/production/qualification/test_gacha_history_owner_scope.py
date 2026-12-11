"""Portable source contract for Ruler-owned Gacha History."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]


class GachaHistoryOwnerScope(unittest.TestCase):
    def test_owner_is_checked_before_limit_and_payload_decode(self):
        source = (ROOT / "Source/OfflineGame/Private/UI/OGUiViewModelService.cpp").read_text(
            encoding="utf-8"
        )
        history = source.split("bool FOGUiViewModelService::BuildGachaHistory(", 1)[1]
        history = history.split("\nbool FOGUiViewModelService::", 1)[0]
        self.assertIn("Store.ListWorldEventsPage(", history)
        self.assertIn("Cursor = Next;", history)
        owner = history.index("Event.PrimaryEntity == RulerId")
        self.assertLess(owner, history.index("Events.Add(MoveTemp(Event));"))
        self.assertLess(owner, history.index("if (Events.Num() == Limit)"))
        self.assertLess(owner, history.index("FJsonSerializer::Deserialize("))
