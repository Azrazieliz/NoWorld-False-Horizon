"""Portable source contract for the Director terminal activation witness."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGWorldDirectorService.cpp"


class DirectorTerminalActivationTests(unittest.TestCase):
    def test_completion_requires_one_direct_causal_same_content_activation(self):
        body = SOURCE.read_text(encoding="utf-8").split("::CompleteSchedule(", 1)[1].split(
            "\nbool FOGWorldDirectorService::", 1)[0]
        self.assertIn('TEXT("world_director.activated"), false, 2, Activation', body)
        self.assertIn("Activation.Num() != 1", body)
        self.assertIn("Activation[0].PrimaryEntity != ScheduleId", body)
        self.assertIn("Activation[0].WorldTick < Schedule.ScheduledStartWorldTick", body)
        self.assertIn("WorldTick < Activation[0].WorldTick", body)
        self.assertIn("ActivatedContent != Schedule.ContentId.ToString()", body)
        self.assertLess(body.index("ActivatedContent !="), body.index("Store.UpsertWorldDirectorSchedule("))


if __name__ == "__main__":
    unittest.main()
