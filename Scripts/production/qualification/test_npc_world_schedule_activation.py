"""Portable authority contract for native NPC movement start and checkpoint."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGFoundationWorldSimulationRuntime.cpp"


class NpcWorldScheduleActivationTests(unittest.TestCase):
    def test_active_physical_schedule_requires_direct_canonical_activation_before_projection(self):
        src = SOURCE.read_text(encoding="utf-8")
        read = src.split("::ReadCanonical(", 1)[1].split("::ActivateDue(", 1)[0]
        self.assertIn('if (State.Schedule.Status == TEXT("active"))', read)
        self.assertIn("FOGWorldDirectorService(Store).ReadCanonicalActivation(State.Schedule, Tick, Activation, Error)", read)
        self.assertLess(read.index("ReadCanonicalActivation("), read.rindex("Out = MoveTemp(State)"))
        self.assertLess(read.index("if (D.bControlledPresence)"), read.index("ReadCanonicalActivation("))

    def test_receipt_protected_projection_is_used_for_active_checkpoint(self):
        src = SOURCE.read_text(encoding="utf-8")
        read = src.split("::Read(", 1)[1].split("::ReadCanonical(", 1)[0]
        self.assertIn("!ReadCanonical(D, Entity, Tick, Out, Error)", read)
        checkpoint = src.split("::Checkpoint(", 1)[1].split("::CheckpointControlled(", 1)[0]
        self.assertLess(checkpoint.index("ReadCanonical(D, Expected.EntityId, Tick, Current, Error)"),
                        checkpoint.index("UpdatePhysicalPresence("))


if __name__ == "__main__":
    unittest.main()
