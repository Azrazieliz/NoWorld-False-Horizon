from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class GachaMRWorldFantasmTrigger(unittest.TestCase):
    def test_exact_pulled_copy_uses_shared_origin_based_grant_inside_draw(self):
        gacha = (SOURCE / "Gacha/OGGachaService.cpp").read_text()
        writer = gacha.split("bool FOGGachaService::PullInternal(", 1)[1]
        markers = ("Manifestation.CurrentRarity = Selected->Rarity", "Store.AppendWorldEvent(Event, Error)",
                   'Manifestation.CurrentRarity==TEXT("MR")', "AcquireWorldFantasmFromGacha(",
                   "bOwnTransaction && !Store.CommitTransaction(OutError)")
        positions = [writer.index(marker) for marker in markers]
        self.assertEqual(positions, sorted(positions))
        higher = (SOURCE / "Progression/OGHigherOrderProgressionService.cpp").read_text()
        proof = higher.split("::AcquireWorldFantasmFromGacha(", 1)[1]
        proof = proof.split("::GrantFirstWorldFantasmFromAttestedMR(", 1)[0]
        for marker in ['Receipt.EventType!=TEXT("gacha_pull")', "Copy.OriginPullEventId!=Pull",
                       "Receipt.PrimaryEntity!=Copy.OwningRulerId", "Copy.AcquisitionWorldTick!=Tick",
                       "FOGContentId(Identity)!=Copy.IdentityId", "FOGContentId(Version)!=Copy.ActiveVersionId",
                       "GrantFirstWorldFantasmFromAttestedMR(Copy,Pull,Tick,Error)"]:
            self.assertIn(marker, proof)
        for src in ("OGStartingRegionPresentation.cpp", "OGNativeGachaReview.cpp"):
            self.assertIn("*Store,Core->GetOptionalPackageHost()",
                          (SOURCE / "World" / src).read_text())
