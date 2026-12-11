from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Progression"


class VersionRetainedGearChronologyTests(unittest.TestCase):
    def test_exact_custody_and_as_of_gear_precede_both_version_writers(self):
        cpp = (ROOT / "OGCharacterProgressionService.cpp").read_text(encoding="utf-8")
        evidence = cpp.split("::ValidateRetainedVersionEquipment(", 1)[1]
        evidence, transition = evidence.split("::TransitionResolved(", 1)
        markers = ("RequireExclusiveEquipmentClaim(Store,Binding,Error)",
                   "Catalog.FindRule(Next,B.SlotId,Item)",
                   "ReadAvailableAt(Item,WorldTick,Available,Error)", "if (!Available)")
        indices = [evidence.index(marker) for marker in markers]
        self.assertEqual(indices, sorted(indices))
        grand = (ROOT / "OGGrandConvergenceService.cpp").read_text(encoding="utf-8")
        self.assertIn("bResultFound && ExistingResult.ActiveVersionId!=ResultManifestation.ActiveVersionId", grand)
        for writer in [transition, grand]:
            indices = [writer.index(marker) for marker in (
                "ValidateRetainedVersionEquipment(", "CaptureOwnedStatTransition(",
                "Store.UpsertManifestationWithVersionEvidence(", "AppendOwnedStatTransitionReceipt(")]
            self.assertEqual(indices, sorted(indices))
            self.assertIn("Catalog,Vitality,OutError,WorldTick)" if writer is grand else "MechanicalCatalog,Before,Error,WorldTick)", writer)
