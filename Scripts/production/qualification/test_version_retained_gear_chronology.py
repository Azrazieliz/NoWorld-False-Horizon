from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Progression/OGCharacterProgressionService.cpp"


class VersionRetainedGearChronologyTests(unittest.TestCase):
    def test_exact_custody_and_as_of_gear_precede_body_and_vitality_transition(self):
        cpp = SOURCE.read_text(encoding="utf-8").split(
            "bool FOGCharacterProgressionService::TransitionResolved(", 1)[1]
        unique = cpp.index("RequireExclusiveEquipmentClaim(Store,Binding,Error)")
        compatible = cpp.index("Catalog.FindRule(Next,B.SlotId,Item)")
        cutoff = cpp.index("ReadAvailableAt(Item,WorldTick,Available,Error)")
        admitted = cpp.index("if (!Available)", cutoff)
        capture = cpp.index("Vitality.CaptureOwnedStatTransition(")
        write = cpp.index("Store.UpsertManifestationWithVersionEvidence(")
        receipt = cpp.index("Vitality.AppendOwnedStatTransitionReceipt(")
        self.assertEqual(sorted([unique, compatible, cutoff, admitted, capture, write, receipt]),
                         [unique, compatible, cutoff, admitted, capture, write, receipt])
