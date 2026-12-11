"""Portable shared custody for combat operations mutating persistent World state."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class NativeOperationReceiptRecovery(unittest.TestCase):
    def test_receipt_joins_exact_canonical_operation_parent_fields(self):
        cpp = (SOURCE / "Combat/OGCanonicalCombatOperations.cpp").read_text()
        self.assertIn('Battle!=BattleId.ToString()', cpp)
        self.assertIn('Source!=Log.SourceUnitId.ToString()', cpp)
        self.assertIn('Target!=Log.TargetUnitId.ToString()', cpp)
        self.assertIn('Skill!=Log.SkillId.ToString()', cpp)
        self.assertIn("BuildOperationReceiptId(BattleId,FOGEntityId(ActionId),static_cast<int32>(Index)", cpp)
        self.assertIn("Expected!=Log.CanonicalReceiptId", cpp)

    def test_commit_and_recovery_use_same_typed_verifier(self):
        journal = (SOURCE / "Runtime/OGGameCoreCombatOperations.cpp").read_text()
        self.assertIn("FOGCanonicalCombatOperations::ReadVerifiedReceipt", journal)
        self.assertIn("Child.WorldTick!=Event.WorldTick", journal)
        recovery = (SOURCE / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        boundary = recovery.split("bool UOGGameCoreSubsystem::RestoreOwnedNativeEncounterForReceipt", 1)[1]
        self.assertLess(boundary.index("FOGCanonicalCombatOperations::ReadVerifiedReceipt"),
                        boundary.index("OwnedLuminousTurnBattle=MoveTemp(Candidate)"))


if __name__ == "__main__":
    unittest.main()
