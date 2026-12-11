from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class AuthoredMRWorldFantasmTrigger(unittest.TestCase):
    def test_exact_published_origin_grade_is_awarded_atomically_at_mr(self):
        src = (SOURCE / "Progression/OGHigherOrderProgressionService.cpp").read_text()
        proof = src.split("::AcquireWorldFantasmFromDevelopment(", 1)[1]
        proof = proof.split("::UnlockOrEvolveWorldFantasm(", 1)[0]
        for marker in ("Store.IsWriteTransactionActive()", 'Receipt.EventType!=TEXT("character.development_applied")',
                       "Receipt.WorldTick!=Tick", "Receipt.PrimaryEntity!=CopyId", "OriginGradeBands",
                       "Source->Identity.OriginRarity", "ResolveWorldFantasmGradeSource(Copy.IdentityId,PackageHost,true",
                       "State.UnlockedWorldTick=State.UpdatedWorldTick=Tick",
                       "Store.UpsertManifestationWorldFantasmState(State,Error)",
                       'AppendHigherOrderHistory(Store,CopyId,TEXT("progression.world_fantasm_unlocked")'):
            self.assertIn(marker, proof)
        self.assertNotIn("State.ExpressionProfileId=", proof)
        development = (SOURCE / "Progression/OGCharacterDevelopmentService.cpp").read_text()
        action = development.split("bool FOGCharacterDevelopmentService::Apply(", 1)[1]
        applied = action.split("AppendOwnedStatTransitionReceipt(", 1)[1]
        self.assertIn('Quote.Current.CurrentRarity!=TEXT("MR") && Quote.Result.CurrentRarity==TEXT("MR")', applied)
        self.assertLess(applied.index("AcquireWorldFantasmFromDevelopment("), applied.index("Store.CommitTransaction("))
        session = (SOURCE / "Runtime/OGGate12RulerSessionDevelopment.cpp").read_text()
        self.assertIn("Development(*Store,Core->GetOptionalPackageHost())", session)
