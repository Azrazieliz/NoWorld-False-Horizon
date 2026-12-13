"""Private world mutation call sites must remain within their declared native owners."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame"
OWNERS = {
    "UpsertManifestationWithVersionEvidence": {"Private/Progression/OGCharacterProgressionService.cpp",
                                               "Private/Progression/OGGrandConvergenceService.cpp"},
    "UpsertFactorInstance": {"Private/Progression/OGFactorService.cpp", "Private/Progression/OGFactorDevelopment.cpp"},
    "UpsertFactorLineage": {"Private/Progression/OGFactorService.cpp"},
    "UpsertEntitySkill": {"Private/Progression/OGCharacterProgressionService.cpp"},
    "UpsertSkillProvenance": {"Private/Progression/OGCharacterProgressionService.cpp"},
    "UpsertDispatchObjective": {"Private/World/OGDispatchService.cpp"},
    "UpsertDispatchConstraint": {"Private/World/OGDispatchService.cpp"},
    "UpsertEntityTranscendenceState": {"Private/Progression/OGHigherOrderProgressionService.cpp"},
    "UpsertManifestationWorldFantasmState": {"Private/Progression/OGHigherOrderProgressionService.cpp"},
    "UpsertProtagonistWorldManifestationState": {"Private/Progression/OGHigherOrderProgressionService.cpp"},
    "UpsertGrandClassSeat": {"Private/Progression/OGClassRecognitionService.cpp"},
    "DeleteGrandClassSeat": {"Private/Progression/OGClassRecognitionService.cpp"},
    "SetManifestationAnchor": {"Private/World/OGTerritoryControlService.cpp",
                               "Private/Runtime/OGFoundationWorldSimulationRuntime.cpp"},
    "UpsertCharacterConvergence": {"Private/Progression/OGGrandConvergenceService.cpp"},
    "UpsertCharacterConvergenceSource": {"Private/Progression/OGGrandConvergenceService.cpp"},
}


class PrivateWorldMutationOwnershipTests(unittest.TestCase):
    def test_factor_backend_is_private_on_both_store_views(self):
        for relative in ("Public/Persistence/OGWorldStore.h", "Private/Persistence/OGSQLiteWorldStore.h"):
            header = (SOURCE / relative).read_text(encoding="utf-8-sig")
            private = header.rsplit("\nprivate:", 1)[1]
            for method in ("UpsertFactorInstance", "UpsertFactorLineage"):
                self.assertIn(f"virtual bool {method}(", private)

    def test_native_call_sites_stay_inside_authorized_services(self):
        pattern = re.compile(r"(?:\.|->)\s*(" + "|".join(OWNERS) + r")\s*\(")
        found = {name: set() for name in OWNERS}
        for path in SOURCE.rglob("*"):
            if path.suffix not in (".h", ".cpp"):
                continue
            for name in pattern.findall(path.read_text(encoding="utf-8-sig", errors="replace")):
                found[name].add(path.relative_to(SOURCE).as_posix())
        self.maxDiff = None
        self.assertEqual(found, OWNERS)
        development = (SOURCE / "Private/Progression/OGFactorDevelopment.cpp").read_text()
        self.assertIn("bool FOGFactorService::ApplyQualifiedDevelopment", development)
        self.assertLess(development.index("FTransaction Mutation"), development.index("Store.UpsertFactorInstance"))
        self.assertLess(development.index("Store.UpsertFactorInstance"), development.index("Mutation.Commit()"))

    def test_donor_debit_and_receipt_stay_under_private_factor_authority(self):
        header = (SOURCE / "Public/Progression/OGFactorService.h").read_text()
        private = header.split("private:", 1)[1]
        self.assertIn("friend class FOGCharacterAdvancementService;", private)
        self.assertIn("bool CommitQualifiedContribution(", private)
        advancement = (SOURCE / "Private/Progression/OGCharacterAdvancementService.cpp").read_text()
        self.assertNotIn("Store.UpsertFactorInstance(", advancement)
        self.assertLess(advancement.index("ApplyQualifiedDevelopment(Next"),
                        advancement.index("CommitQualifiedContribution(Request"))
        self.assertLess(advancement.index("CommitQualifiedContribution(Request"),
                        advancement.index("Dispositions.Add("))
        development = (SOURCE / "Private/Progression/OGFactorDevelopment.cpp").read_text()
        debit = development.split("bool FOGFactorService::CommitQualifiedContribution(", 1)[1]
        mutation = debit.index("Store.UpsertFactorInstance(Remaining,Tick,Error)")
        for guard in ("Store.IsWriteTransactionActive()", "TryReadWorldEvent(QualificationId",
                      "TryReadWorldEvent(OperationReceipt", "TryReadWorldEvent(Donor.DispositionReceipt",
                      "CompareScriptStruct(&Donor.Factor,&Remaining,0)",
                      "RequireOutsideCommittedEncounter(Remaining.OwnerEntityId,Error)",
                      "FTransaction Mutation"):
            self.assertLess(debit.index(guard), mutation)
        receipt = debit.index('TEXT("factor.contribution_spent")')
        self.assertLess(mutation, receipt)
        self.assertLess(receipt, debit.index("Mutation.Commit()"))


if __name__ == "__main__":
    unittest.main()
