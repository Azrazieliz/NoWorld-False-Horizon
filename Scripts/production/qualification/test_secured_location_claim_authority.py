"""Portable source contract for shared tactical/strategic secured Location proof."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class SecuredLocationClaimsTests(unittest.TestCase):
    def test_consumers_use_the_same_location_level_control_proof(self):
        for file in ("World/OGGatheringDispatch.cpp", "World/OGProjectService.cpp",
                     "Runtime/OGGameCoreRulerTurnCommands.cpp"):
            with self.subTest(file=file):
                self.assertIn(".HasSecuredControlAtLocation(", (ROOT / file).read_text(encoding="utf-8"))

    def test_project_start_and_role_edit_check_exact_physical_control_before_mutation(self):
        strategy = (ROOT / "Runtime/OGFoundationStrategicRuntime.cpp").read_text(encoding="utf-8")
        execution = strategy.split("Result.bChanged = true;", 1)[1]
        start = execution.split("case EOGFoundationStrategicAction::StartProject:", 1)[1].split(
            "case EOGFoundationStrategicAction::RefreshProject:", 1)[0]
        self.assertIn("Context.LocationId, Context.OwnerId, Context.TerritoryId, C.WorldTick", start)
        self.assertLess(start.index(".HasSecuredControlAtLocation("), start.index(".StartProject("))
        self.assertIn("if (!bSecured) return Fail", start)

        project = (ROOT / "World/OGProjectService.cpp").read_text(encoding="utf-8")
        assignment = project.split("bool FOGProjectService::SetOwnedPhaseAssignment(", 1)[1].split(
            "bool FOGProjectService::AssignProjectRole(", 1)[0]
        self.assertIn("Project.LocationId, Owner, FOGEntityId(), Tick, bControlled", assignment)
        self.assertLess(assignment.index(".HasSecuredControlAtLocation("), assignment.index("if (!bControlled)"))
        self.assertLess(assignment.index("if (!bControlled)"), assignment.index("Store.UpsertProjectAssignment(Assignment, Error, &Authority)"))

    def test_foreign_claim_checked_across_all_live_territories(self):
        source = (ROOT / "World/OGTerritoryControlService.cpp").read_text(encoding="utf-8")
        self.assertIn("::HasSecuredControlAtLocation(", source)
        body = source.split("::HasSecuredControlAtLocation(", 1)[1].split(
            "\nbool FOGTerritoryControlService::", 1)[0]
        self.assertIn("ListActiveClaimsForLocation(LocationId, Claims, OutError, WorldTick)", body)
        self.assertIn("!IsEffectiveState(Claim.ControlState) || !CurrentClaimCanProveAt(Claim, WorldTick)", body)
        self.assertIn("if (Claim.RulerId != RulerId)", body)
        self.assertIn("JointSovereignties.Add(Joint)", body)
        self.assertLess(body.index("!JointSovereignties.Contains(Joint)) return true;"),
                        body.index("Claim.TerritoryId == RequiredTerritoryId"))
        self.assertIn("bOutSecured = bHasOwnedClaim;", body)


if __name__ == "__main__":
    unittest.main()
