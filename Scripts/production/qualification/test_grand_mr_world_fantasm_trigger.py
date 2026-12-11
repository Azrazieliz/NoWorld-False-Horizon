from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Progression"


class GrandMRWorldFantasmTrigger(unittest.TestCase):
    def test_exact_convergence_receipt_reuses_owned_grade_trigger_before_commit(self):
        grand = (SOURCE / "OGGrandConvergenceService.cpp").read_text()
        action = grand.split('FName(TEXT("character.grand_convergence"))', 1)[1]
        self.assertIn('ExistingResult.CurrentRarity!=TEXT("MR")', action)
        self.assertLess(action.index("Store.AppendWorldEvent(Event,OutError)"),
                        action.index("AcquireWorldFantasmFromConvergence("))
        self.assertLess(action.index("AcquireWorldFantasmFromConvergence("),
                        action.index("Store.CommitTransaction("))
        state = (SOURCE / "OGHigherOrderProgressionService.cpp").read_text()
        proof = state.split("::AcquireWorldFantasmFromConvergence(", 1)[1]
        proof = proof.split("::GrantFirstWorldFantasmFromAttestedMR(", 1)[0]
        self.assertIn('Receipt.EventType!=TEXT("character.grand_convergence")', proof)
        self.assertIn("Row.ConvergenceId==Convergence && Row.ResultManifestationId==CopyId", proof)
        self.assertIn("Row.WorldTick==Tick && Row.RuleId==FOGContentId(Rule)", proof)
        self.assertIn("return GrantFirstWorldFantasmFromAttestedMR(Copy,Cause,Tick,Error)", proof)
