from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Progression/OGGrandConvergenceService.cpp"


class GrandSourceEquipmentProvenanceTests(unittest.TestCase):
    def test_exact_equipment_provenance_is_frozen_before_source_retirement(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        order = ["Store.ListEquipmentBindings(SourceId,Bindings,OutError)",
                 "RequireExclusiveEquipmentClaim(Store,Binding,OutError)",
                 "ReadAvailableAt(Item,WorldTick,Available,OutError)",
                 'SetStringField(TEXT("item_history_json"),Item.HistoryStateJson)',
                 'SetArrayField(TEXT("source_equipment_evidence"),SourceEquipmentEvidence)',
                 "Store.UpsertCharacterConvergence(", "Store.SetManifestationLifecycle("]
        indices = [cpp.index(marker) for marker in order]
        self.assertEqual(indices, sorted(indices))
        self.assertIn("Store.BeginTransaction(OutError)", cpp)
        self.assertNotIn("Store.UpsertEquipmentBinding(", cpp)
        self.assertNotIn("Store.DeleteEquipmentBindingsForItem(", cpp)
