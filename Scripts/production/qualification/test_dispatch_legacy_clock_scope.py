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

    def test_exact_start_receipt_owns_runnable_deadline(self):
        cpp = (ROOT / "World/OGGatheringDispatch.cpp").read_text()
        timer = cpp.split("bool MatchesDispatchTimer(",1)[1].split("bool FindIssuedDeadline(",1)[0]
        self.assertIn('Timer.Status == TEXT("completed") && Order.Status == EOGDispatchStatus::Active',timer)
        finder = cpp.split("bool FindIssuedDeadline(",1)[1].split("bool RegisterOrder(",1)[0]
        for marker in ("Event.PrimaryEntity != Order.OwnerEntityId", "Event.WorldTick != Order.StartWorldTick",
                       "Event.RelatedEntities.Contains(Plan.Origin)", 'TryGetArrayField(TEXT("participant_ids"), Party)',
                       "Member != Participant.ToString()", 'GuidField(*Receipt, TEXT("deadline_schedule_id"), IssuedSchedule)',
                       "Store.TryReadWorldDirectorSchedule(IssuedSchedule", "Legacy authored Dispatch has more than one compatible deadline"):
            self.assertIn(marker, finder)
        start = cpp.split("::Start(",1)[1].split("::AttachClock(",1)[0]
        self.assertLess(start.index('SetStringField(TEXT("deadline_schedule_id")'), start.index("Store.AppendWorldEvent(Event"))
        self.assertIn("VerifyIssuedDeadline(Store, Order, Current, Error, &Issuance)", cpp.split("::Resolve(",1)[1])
        service = (ROOT / "World/OGDispatchService.cpp").read_text()
        self.assertIn("FOGGatheringDispatch::VerifyIssuedDeadline(Store, Dispatch, Schedule, Error)", service)


    def test_unissued_authored_rows_neither_hold_party_nor_surface_as_orders(self):
        cpp = (ROOT / "World/OGGatheringDispatch.cpp").read_text()
        reservations = cpp.split("::ReadAssignedParticipants(",1)[1].split("::IsAssigned(",1)[0]
        self.assertIn("if (ClaimsAuthoredDispatchPolicy(Order))",reservations)
        self.assertLess(reservations.index("if (!Issued.ScheduleId.IsValid()) continue"),
                        reservations.index("Assigned.Add(Participant)"))
        orders = cpp.split("::ReadOrders(",1)[1].split("::ReadSummary(",1)[0]
        self.assertIn("if (Issued.ScheduleId.IsValid()) Out.Add",orders)



if __name__ == "__main__":
    unittest.main()
