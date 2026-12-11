"""Portable source contract for terminal receipt validation and its consumers."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class DirectorTerminalProofTests(unittest.TestCase):
    def test_terminal_proof_checks_direct_legacy_and_exact_current_bindings(self):
        src = (ROOT / "World/OGWorldDirectorService.cpp").read_text()
        body = src.split("bool FOGWorldDirectorService::ReadCanonicalCompletion(", 1)[1].split(
            "bool FOGWorldDirectorService::HasCanonicalFirstReleaseWitness(", 1)[0]
        self.assertIn("ReadCanonicalActivation(Schedule, ObservedWorldTick, Activation, OutError, true)", body)
        self.assertIn("Completion.Num() != 1", body)
        self.assertIn("Completion[0].PrimaryEntity != Schedule.ScheduleId", body)
        self.assertIn("Completion[0].WorldTick < Activation.WorldTick", body)
        self.assertIn("Completion[0].WorldTick > ObservedWorldTick", body)
        self.assertIn("ActivatedId != Activation.EventId.ToString()", body)
        self.assertIn("ActivatedTick != LexToString(Activation.WorldTick)", body)
        self.assertIn("if (bHasActivationId || bHasActivationTick)", body)

    def test_completion_must_be_proved_before_queue_pruning_or_npc_replay(self):
        runtime = (ROOT / "Runtime/OGCanonicalClockRuntime.cpp").read_text()
        staging = runtime.split("bool FOGCanonicalClockRuntime::StageDueAction(", 1)[1].split(
            "bool FOGCanonicalClockRuntime::RegisterDueAction(", 1)[0]
        self.assertIn("return Director.ReadCanonicalCompletion(Schedule, State.CurrentWorldTick", staging)
        drain = runtime.split("bool FOGCanonicalClockRuntime::DrainDueActions(", 1)[1]
        self.assertLess(drain.index("Director.ReadCanonicalCompletion("), drain.index("Completed.Add(Action.ScheduleId)"))
        npc = (ROOT / "Runtime/OGFoundationWorldSimulationRuntime.cpp").read_text()
        self.assertIn("ReadCanonicalCompletion(State.Schedule, Tick, Completion, Error)", npc)


if __name__ == "__main__":
    unittest.main()
