"""Portable source contract for legacy authored Dispatch clock ownership."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class DispatchLegacyClockScopeTests(unittest.TestCase):
    def test_exact_dispatch_resolver_and_owner_are_proved_from_saved_order(self):
        src = (ROOT / "World/OGDispatchService.cpp").read_text()
        proof = src.split("bool FOGDispatchService::VerifyAuthoredClockOwnership(", 1)[1]
        for marker in ('TEXT("dispatch_id")', "Key != AuthoredResolverKey()",
                       "Schedule.ContentId != AuthoredDueContentId(DispatchId)",
                       "Store.TryReadDispatch(DispatchId", "Dispatch.OwnerEntityId != ScopeId",
                       "Dispatch.ResolveWorldTick != Schedule.ScheduledStartWorldTick",
                       "Dispatch.ResolutionSeed != Schedule.ResolutionSeed",
                       "IsOwnedAuthoredDispatchPolicy(Dispatch.AbortPolicyJson)"):
            self.assertIn(marker, proof)
        gathering = (ROOT / "World/OGGatheringDispatch.cpp").read_text()
        self.assertIn("return FOGDispatchService::AuthoredDueContentId(Dispatch)", gathering)

    def test_binding_runs_at_registration_and_drain_before_offline_governance(self):
        clock = (ROOT / "Runtime/OGCanonicalClockRuntime.cpp").read_text()
        self.assertIn("VerifyAuthoredClockOwnership(Store, Schedule, Key, ScopeId, Error)", clock)
        stage = clock.split("bool FOGCanonicalClockRuntime::StageDueAction(", 1)[1]
        self.assertLess(stage.index("ValidateDueResolverBinding(Store,Schedule,Key,ScopeId,OutError)"),
                        stage.index("Candidate.Add(Action)"))
        drain = clock.split("bool FOGCanonicalClockRuntime::DrainDueActions(", 1)[1]
        self.assertLess(drain.index("ValidateDueResolverBinding(Store,Current"),
                        drain.index("EvaluateOfflineCatchupGovernor("))


if __name__ == "__main__":
    unittest.main()
