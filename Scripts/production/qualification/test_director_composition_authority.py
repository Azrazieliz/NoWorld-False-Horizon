"""Portable source contract for separating Director composition and delay decisions."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGWorldDirectorService.cpp"


class DirectorCompositionAuthorityTests(unittest.TestCase):
    def test_composed_delay_keeps_the_original_participants_and_basis(self):
        src = SOURCE.read_text(encoding="utf-8")
        delay = src.split("::DelayScheduleWithinAuthoredBound(", 1)[1].split(
            "::ActivateDueContent(", 1)[0]
        self.assertIn("ReadInitialComposition(Schedule, InitialProvenance, InitialParticipants, OutError)", delay)
        self.assertIn("ProposedParticipants != InitialParticipants", delay)
        self.assertLess(delay.index("ProposedParticipants != InitialParticipants"),
                        delay.index("Store.UpsertWorldDirectorSchedule("))
        self.assertNotIn("Schedule.DecisionProvenanceJson =", delay)
        self.assertLess(delay.index("Store.AppendWorldEvent(Event, OutError)"),
                        delay.index("Store.UpsertWorldDirectorSchedule(Schedule, DecisionWorldTick, OutError, Event.EventId)"))
        self.assertIn("previous_start_i64", delay)
        self.assertIn("new_start_i64", delay)

    def test_composed_activation_requires_unique_exact_original_receipt(self):
        src = SOURCE.read_text(encoding="utf-8")
        self.assertIn("::ReadInitialComposition(", src)
        proof = src.split("::ReadInitialComposition(", 1)[1].split(
            "\nbool FOGWorldDirectorService::", 1)[0]
        self.assertIn("world_director.scheduled", proof)
        self.assertIn("Receipts.Num() != 1", proof)
        self.assertIn("Template != Schedule.TemplateId.ToString()", proof)
        self.assertIn("Seed != Schedule.ResolutionSeed", proof)
        self.assertIn("Epoch != Receipts[0].WorldTick", proof)
        activation = src.split("::ActivateDueContent(", 1)[1].split("::CompleteSchedule(", 1)[0]
        self.assertLess(activation.index("ReadInitialComposition("), activation.index("Store.UpsertContentUnlockState("))
        self.assertRegex(activation, r"\*ActivationProvenance,\s*\*ExactEvidence\);")


if __name__ == "__main__":
    unittest.main()
