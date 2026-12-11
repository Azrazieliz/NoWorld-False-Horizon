"""Portable source contract for headless recovery of committed Project timers."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class ProjectHeadlessDeadlineRecoveryTests(unittest.TestCase):
    def test_core_restores_existing_timers_before_offline_resolution(self):
        src = (ROOT / "OGGameCoreSubsystem.cpp").read_text(encoding="utf-8").split(
            "::InitializeCanonicalClock(", 1)[1]
        self.assertIn("StrategicRuntime->RestoreProjectDeadlines(*CanonicalClock,OutError)", src)
        self.assertLess(src.index("RegisterClockResolvers(*CanonicalClock)"),
                        src.index("RestoreProjectDeadlines(*CanonicalClock"))
        self.assertLess(src.index("RestoreProjectDeadlines(*CanonicalClock"), src.index("CatchupOffline("))

    def test_project_and_phase_registrations_reuse_issued_schedule_with_typed_proof(self):
        src = (ROOT / "OGFoundationStrategicRuntime.cpp").read_text(encoding="utf-8")
        self.assertIn("::RestoreProjectDeadlines(", src)
        body = src.split("::RestoreProjectDeadlines(", 1)[1].split(
            "\nbool FOGFoundationStrategicRuntime::", 1)[0]
        self.assertIn("Store.ListWorldEventsPage(", body)
        self.assertIn("ActionKey(EOGFoundationStrategicAction::ScheduleContent)", body)
        self.assertIn("Schedule.ContentId != StrategicDueContent", body)
        self.assertIn("Owner!=Event.PrimaryEntity", body)
        self.assertIn("CheckProjectPhaseDeadline(Store, Project, Due, Error)", body)
        self.assertIn("Project.ResolveWorldTick != Due", body)
        self.assertIn("Clock.CommitTransactionWithDueActions(", body)
        self.assertNotIn(".ScheduleEligibleContent(", body)
        self.assertNotIn("ScheduleDueAction(", body)

    def test_timing_only_work_also_gets_its_own_issued_canonical_deadline(self):
        definition = (ROOT.parent / "World/OGTerritoryProjectDefinition.cpp").read_text()
        issuance = definition.split("bool UOGTerritoryProjectDefinition::Issue(", 1)[1]
        admission = issuance.index("if (Phase.ResolveWorldTick > WorldTick && Phase.ResolveWorldTick < Command.DueWorldTick)")
        self.assertLess(admission, issuance.index("PhaseDeadlines.AddUnique(Phase.ResolveWorldTick)"))
        self.assertNotIn("Authored.Plan.IsConfigured()", issuance)
        self.assertLess(issuance.index('TEXT("project_phase")'), issuance.index("Clock->CommitTransactionWithDueActions"))
        runtime = (ROOT / "OGFoundationStrategicRuntime.cpp").read_text()
        verifier = runtime.split("bool CheckProjectPhaseDeadline(", 1)[1].split(
            "::RestoreProjectDeadlines(", 1)[0]
        self.assertIn("if (Phase.ResolveWorldTick != DueTick) continue;", verifier)
        self.assertIn("return FOGProjectPhasePlan::ReadFrom(Phase.PayloadJson, Plan, Error)", verifier)
        self.assertNotIn("Plan.IsConfigured()", verifier)


    def test_stopped_work_reconciles_its_issued_timer_without_a_second_effect(self):
        src = (ROOT / "OGFoundationStrategicRuntime.cpp").read_text()
        restore = src.split("::RestoreProjectDeadlines(",1)[1].split("::ScheduleDueAction(",1)[0]
        self.assertIn("Project.Status == EOGProjectStatus::Failed", restore)
        self.assertIn("Project.Status == EOGProjectStatus::Cancelled", restore)
        self.assertIn("Project.Status != EOGProjectStatus::Active && !bStoppedWork", restore)
        self.assertLess(restore.index("if (!bIssued) continue;"), restore.index("const bool bStoppedWork"))
        self.assertLess(restore.index("const bool bStoppedWork"), restore.index("CheckProjectPhaseDeadline("))
        refresh = src.split("case EOGFoundationStrategicAction::RefreshProject:\n    {",1)[1]
        refresh = refresh.split("case EOGFoundationStrategicAction::StartDispatch:",1)[0]
        self.assertIn('Outcome->SetStringField(TEXT("observed_terminal_status")', refresh)
        self.assertLess(refresh.index("Result.bChanged ="), refresh.index("observed_terminal_status"))
        service = (ROOT.parent / "World/OGProjectService.cpp").read_text().split("::RefreshProject(",1)[1]
        self.assertIn("PreviousStatus == EOGProjectStatus::Active || PreviousStatus == EOGProjectStatus::Completed",
                      service.split("::SetProjectPhase(",1)[0])



if __name__ == "__main__":
    unittest.main()
