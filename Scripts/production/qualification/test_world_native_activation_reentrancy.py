"""Portable ordering check for native navigation after committed callbacks."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World/OGWorldSimulationReceiver.cpp"


class NativeActivationReentrancyTests(unittest.TestCase):
    def test_committed_activation_does_not_reuse_released_or_rebound_actor(self):
        cpp = SOURCE.read_text()
        refresh = cpp.split("void UOGWorldSimulationReceiver::Refresh()", 1)[1]
        scheduled = refresh.split('if (Accepted.Schedule.Status == TEXT("scheduled"))', 1)[1].split(
            "if (bArrivalPending)", 1)[0]
        activation = scheduled.index("Runtime.ActivateDue(*Definition")
        refresh_state = scheduled.index("Runtime.Read(*Definition, Entity")
        for marker in ("Prepared.Get() != Definition.Get()", "CoreProof.Get() != Core",
                       "PawnProof.Get() != Pawn", "ControllerProof.Get() != AI",
                       "!RegistryProof->Owns(Entity, this)", "Core->GetWorldStore() != Store",
                       "ResolveUniqueLocationFrame(", "HasExistingBodyActivity(",
                       "GetStatus() != EPathFollowingStatus::Idle"):
            self.assertLess(activation, scheduled.index(marker))
            self.assertLess(scheduled.index(marker), refresh_state)
        self.assertIn("Accepted = MoveTemp(AfterActivation)", scheduled)


if __name__ == "__main__":
    unittest.main()
