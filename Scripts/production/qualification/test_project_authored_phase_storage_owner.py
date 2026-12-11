"""Portable storage/admission contract for the installed production phase plan."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class ProjectAuthoredPhaseStorageOwnerTests(unittest.TestCase):
    def test_generic_raw_phase_mutation_cannot_bypass_authored_order_receipt(self):
        src = (SRC / "Private/Persistence/OGSQLiteWorldStore.StrategyExpansion.cpp").read_text()
        writer = src.split("bool FOGSQLiteWorldStore::UpsertProjectPhase(", 1)[1]
        txn = writer.index("BeginTransaction(OutError)")
        receipt = writer.index("RequiresOwnedProjectExecution(Parent")
        mutation = writer.index("sqlite3_prepare_v2(")
        self.assertLess(txn, receipt)
        self.assertLess(receipt, mutation)
        proof = src.split("bool FOGSQLiteWorldStore::RequiresOwnedProjectExecution(", 1)[1].split(
            "bool FOGSQLiteWorldStore::UpsertProjectPhase(", 1)[0]
        for marker in ('ListWorldEventsPage(Parent.ProjectId',
                       'Event.PrimaryEntity != Parent.OwnerEntityId', 'Event.RelatedEntities[0] != Parent.ProjectId',
                       'Proof->HasField(TEXT("project_due_tick_exact"))'):
            self.assertIn(marker, proof)
        self.assertLess(writer.index("if (!Authority)"), mutation)

    def test_issued_policy_has_no_generic_edit_route(self):
        service = (SRC / "Private/World/OGProjectService.cpp").read_text()
        public = service.split("bool FOGProjectService::SetProjectPhase(", 1)[1]
        self.assertIn("SetProjectPhaseInternal(Phase, OutError, false)", public)
        self.assertIn("bIssuedPlan ? &Authority : nullptr", public)
        authored = (SRC / "Private/World/OGTerritoryProjectDefinition.cpp").read_text()
        self.assertIn("Projects.SetProjectPhaseInternal(Phase, Error, true)", authored)
        handler = service.split("bool FOGProjectService::RefreshProjectPhases(", 1)[1]
        self.assertLess(handler.index("AppendProjectPhaseReceipt("),
                        handler.index("Store.UpsertProjectPhase(Phase, OutError, &Authority)"))


if __name__ == "__main__":
    unittest.main()
