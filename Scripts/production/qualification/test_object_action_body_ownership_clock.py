"""Portable contract for acquisition-time custody of shared object actions."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Objects/OGObjectActionService.cpp").read_text()


class ObjectActionBodyOwnershipClock(unittest.TestCase):
    def test_inventory_and_direct_effect_targets_exist_at_action_tick(self):
        stock = SOURCE.split("bool OwnedItems(", 1)[1].split("const UOGObjectDefinition* ResolveObject(", 1)[0]
        self.assertIn("M.AcquisitionWorldTick>=0 && M.AcquisitionWorldTick<=Tick", stock)
        health = SOURCE.split("    if (D.RestoreHealthBps>0)", 1)[1].split("    TArray<FOGItemInstanceRecord>", 1)[0]
        self.assertIn("IsOwnedBodyAt(Copy,C.HealthRecipientId,C.RulerId,Tick)", health)
        enhanced = SOURCE.split("    if (D.Kind==EOGObjectActionKind::Enhance)", 1)[1]
        self.assertIn("IsOwnedBodyAt(Wearer,Binding.WearerEntityId,C.RulerId,Tick)", enhanced)

    def test_replay_never_returns_future_outputs_and_verifies_creation_tick(self):
        retry = SOURCE.split("bool FOGObjectActionService::ApplyImpl(", 1)[1].split("    FOGObjectActionPreview Fresh;", 1)[0]
        self.assertIn("Previous.EventId!=RequestId", retry)
        self.assertIn("Previous.WorldTick>Tick", retry)
        self.assertIn("Output.CreatedWorldTick!=Previous.WorldTick", retry)
