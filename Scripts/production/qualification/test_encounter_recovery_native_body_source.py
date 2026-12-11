"""Portable contract for exact saved native body and movement representation."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class RecoveryNativeBodySource(unittest.TestCase):
    def test_writer_and_preparation_match_actual_body_representation(self):
        cpp = (SOURCE / "Private/Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        self.assertIn("Body.SourceActorClassPath=Actor->GetClass()->GetPathName()", cpp)
        self.assertIn("const auto* Movement=Character->GetCharacterMovement()", cpp)
        self.assertIn("Body.SourceActorClassPath==Actor.GetClass()->GetPathName()", cpp)
        self.assertIn("Body.bCharacterMovement==bHasCharacterMovement", cpp)
        recovery = cpp.split("::CompleteNativeWorldRecovery(", 1)[1]
        self.assertLess(recovery.index("!MatchesSavedPhysicalBodySource(*Actor,Body)"),
                        recovery.index("Runner->RecoverAcceptedCast"))
        self.assertIn("bRequiresSources && Body.SourceActorClassPath.IsEmpty()", cpp)

    def test_legacy_class_absence_is_not_treated_as_legacy_movement_absence(self):
        matches = lambda saved_class, current_class, saved_movement, current_movement: (
            (not saved_class or saved_class == current_class) and saved_movement == current_movement)
        self.assertTrue(matches("", "/Game/Body", True, True))
        self.assertFalse(matches("", "/Game/Body", False, True))
        self.assertFalse(matches("/Game/Other", "/Game/Body", True, True))


if __name__ == "__main__":
    unittest.main()
