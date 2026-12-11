"""Portable guard of the exact installed facility lifecycle and production consumer."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"

class OperationalFacilityAuthorityTests(unittest.TestCase):
    def test_completed_order_and_live_facility_are_distinct(self):
        src = (SRC / "Private/World/OGProjectService.cpp").read_text()
        settle = src.split("bool SettleConditionalPhase(",1)[1].split("int32 FOGProjectService::ObservedPendingProgress(",1)[0]
        self.assertIn("Plan.RequiredFacilityOrders",settle)
        self.assertIn("Plan.RequiredOperationalFacilities",settle)
        self.assertLess(settle.index("ReadOperationalFacilityAt(Store, Id, Project.LocationId"),
                        settle.index("Store.SetResourceBalance("))
        self.assertIn("Phase.ResolveWorldTick, bOperational, Receipt, Error",settle)
        self.assertIn("PrepareFacilityChange(Store, Project, Phase",settle)

    def test_facility_mutation_is_part_of_successful_installed_phase_receipt(self):
        src = (SRC / "Private/World/OGProjectService.cpp").read_text()
        writer = src.split("bool AppendProjectPhaseReceipt(",1)[1].split("bool SettleConditionalPhase(",1)[0]
        self.assertIn('Phase.Status != TEXT("completed") || !Store.IsWriteTransactionActive()',writer)
        self.assertLess(writer.index('Store.UpsertEntity(Facility->Facility, TEXT("production_facility")'),
                        writer.index("Store.AppendWorldEvent(Event"))
        self.assertIn('Receipt->SetObjectField(TEXT("facility_state"), Witness)',writer)
        self.assertIn('Receipt->SetArrayField(TEXT("operational_facility_receipts")',writer)
        refresh = src.split("bool FOGProjectService::RefreshProjectPhasesInternal(",1)[1]
        self.assertIn("!bOwnsExecution || !Store.RequiresOwnedProjectExecution(Project, bIssued, OutError) || !bIssued",refresh)
        self.assertLess(refresh.index("SettleConditionalPhase("),refresh.index("Store.UpsertProjectPhase(Phase"))
        self.assertLess(refresh.index("Store.UpsertProjectPhase(Phase"),refresh.index("Store.CommitTransaction("))

    def test_state_is_a_projection_of_all_retained_transitions(self):
        src = (SRC / "Private/World/OGProjectService.cpp").read_text()
        read = src.split("bool ReadFacilityReceipt(",1)[1].split("bool PrepareFacilityChange(",1)[0]
        for marker in ('State.Receipt != Id', 'State.Tick != Event.WorldTick',
                       'Project.LocationId != State.Location', 'Store.RequiresOwnedProjectExecution(Project',
                       'Link != Id.ToString()', 'Plan.FacilityChange.FacilityId != State.Facility',
                       'SameFacilityWitness(Saved, Latest)', 'Retained.Remove(Cursor.Receipt)',
                       'Cursor.Tick <= Tick', 'Prior.Tick > Cursor.Tick',
                       'Prior.bOperational == Cursor.bOperational', 'Facility projection omits a retained transition'):
            self.assertIn(marker,read)

    def test_version_two_cannot_be_injected_by_generic_phase_storage(self):
        storage = (SRC / "Private/Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp").read_text()
        body = storage.split("bool FOGSQLiteWorldStore::UpsertProjectPhase(",1)[1]
        self.assertLess(body.index("&& Plan.HasFacilityAuthority()"),body.index("sqlite3_prepare_v2("))
        plan = (SRC / "Private/World/OGProjectPhasePlan.cpp").read_text()
        self.assertIn('conditional_phase_v2',plan)
        self.assertIn("HasFacilityAuthority() ? PlanFieldV2 : PlanFieldV1",plan)
        self.assertIn('(*Plan)->HasField(TEXT("operational_facility_ids"))',plan)
