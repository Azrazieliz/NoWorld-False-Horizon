"""Portable guard for the native fusion path's additive Concept contract."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SERVICE = ROOT / "Source/OfflineGame/Private/World/OGDomainCoreService.cpp"


class DomainCoreSynthesisSourceContractTests(unittest.TestCase):
    def test_validate_additive_outputs_against_both_lineages_before_writing(self):
        fusion = SERVICE.read_text(encoding="utf-8").split(
            "bool FOGDomainCoreService::FuseCores(", 1
        )[1].split("bool FOGDomainCoreService::RefreshDomainHeartConsequences(", 1)[0]
        for required in (
            "TSet<FString> RetainedConceptIds = ResultConceptIds;",
            "RetainedConceptIds.Add(SourceConcept.ConceptId.ToString());",
            "RetainedConceptIds.Contains(Synthesized.ConceptId.ToString())",
        ):
            self.assertIn(required, fusion)
        absorber = fusion.index("TSet<FString> RetainedConceptIds = ResultConceptIds;")
        absorbed = fusion.index("RetainedConceptIds.Add(SourceConcept.ConceptId.ToString());")
        reject = fusion.index("RetainedConceptIds.Contains(Synthesized.ConceptId.ToString())")
        write = fusion.index("Store.UpsertDomainCoreConcept(")
        self.assertLess(absorber, absorbed)
        self.assertLess(absorbed, reject)
        self.assertLess(reject, write)
        self.assertIn("Store.RollbackTransaction(", fusion[reject:write])


if __name__ == "__main__":
    unittest.main()
