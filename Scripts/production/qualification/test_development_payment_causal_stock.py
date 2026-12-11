"""Portable contract: Manifestation development owns causal material and wallet costs."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class DevelopmentPaymentCausalStock(unittest.TestCase):
    def test_native_quote_and_transaction_read_wallet_and_stock_at_command_time(self):
        src = (ROOT / "Progression/OGCharacterDevelopmentService.cpp").read_text(encoding="utf-8")
        session = (ROOT / "Runtime/OGGate12RulerSessionDevelopment.cpp").read_text(encoding="utf-8")
        self.assertIn("Definition, Preview, OutError, Core->GetCanonicalWorldTick()", session)
        self.assertIn("Store.TryReadResourceBalance(RulerId, Cost.ResourceId, Found, P.Balance, Error, AsOfWorldTick)", src)
        self.assertIn("PreviewItemCosts(Store,RulerId,D.ItemCosts,Out,TokenInput,Error,AsOfWorldTick)", src)
        self.assertIn("FOGPhysicalItemStack::ReadAvailableAt(Item,AsOfWorldTick.GetValue(),bAvailable,Error)", src)
        self.assertIn("Preview(RulerId, ManifestationId, D, Quote, Error, Tick)", src)

    def test_actual_whole_instance_consumption_stamps_exact_time(self):
        src = (ROOT / "Progression/OGCharacterDevelopmentService.cpp").read_text(encoding="utf-8")
        action = src.split("bool FOGCharacterDevelopmentService::Apply(", 1)[1]
        self.assertIn("FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,bAvailable,Error)", action)
        self.assertLess(action.index("FOGPhysicalItemStack::MutationTickField"),
                        action.index("Store.UpsertItemInstance(Item, Tick, Error)"))
        self.assertIn('Change->SetStringField(TEXT("units_exact"),LexToString(Placement.Amount));', action)
