"""Portable full World recovery activation custody checks."""
from pathlib import Path
import unittest

SRC = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"

class WorldRecoveryActivationCustodyTests(unittest.TestCase):
    def test_recovery_releases_only_after_all_same_native_runners_resume(self):
        src = (SRC / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        body = src.split("UOGGameCoreSubsystem::CompleteNativeWorldRecovery", 1)[1]
        placement = body.index("SetActorTransform")
        verify = body.index("FindRunner(Prepared.CastId)!=Runner", placement)
        resume = body.index("ResumePreparedRecoveredCast", verify)
        release = body.index("bNativeRecoveryAwaitingWorld=false", resume)
        self.assertIn("PausePreparedRecoveredCast", body[verify:release])
        self.assertIn("PausePrepared();", body[resume:release])
        self.assertIn("const auto Presentation=NativeWorldRecoveryPresentation", body)
        self.assertIn("const auto State=OwnedLuminousTurnBattle->GetState()", body)
        self.assertNotIn("Runner->RecoverAcceptedCast(Cast,PresentationError)", body)

    def test_native_callbacks_cannot_publish_or_replace_a_partially_restored_world(self):
        src = (SRC / "Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        body = src.split("UOGGameCoreSubsystem::CompleteNativeWorldRecovery", 1)[1]
        fence = body.index("TGuardValue<bool> Activating(bSubmittingNativeAction,true)")
        self.assertLess(fence, body.index("ReconnectParticipantBodies"))
        self.assertLess(fence, body.index("RecoverAcceptedCast(Presentation.Casts"))
        self.assertIn("OwnedLuminousTurnBattle.Get()==RecoveryBattle", body)
        resume = body.index("ResumePreparedRecoveredCast")
        release = body.index("bNativeRecoveryAwaitingWorld=false", resume)
        self.assertIn("FindRunner(Prepared.CastId)!=Runner", body[resume:release])
        self.assertIn("!IsCurrentRecovery()", body[resume:release])

        core = (SRC / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        for signature, first_effect in (
            ("ReleaseCanonicalRuntime(FString*", "CheckpointOwnedNativeEncounter"),
            ("FlushCanonicalClockBoundary(FString&", "PumpCanonicalClock"),
        ):
            boundary = core.split("UOGGameCoreSubsystem::" + signature, 1)[1]
            self.assertLess(boundary.index("if (bSubmittingNativeAction"), boundary.index(first_effect))

    def test_prepared_casts_cannot_advance_until_the_whole_encounter_is_released(self):
        cpp = (SRC / "Combat/OGWorldAbilityExecutionComponent.cpp").read_text()
        tick = cpp.split("UOGWorldAbilityExecutionComponent::TickComponent", 1)[1]
        self.assertLess(tick.index("IsRecoveryPaused()"), tick.index("AdvanceOwnedWorldCombatTime"))
        resume = cpp.split("UOGWorldAbilityExecutionComponent::ResumePreparedRecoveredCast(", 1)[1].split(
            "UOGWorldAbilityExecutionComponent::PausePreparedRecoveredCast", 1)[0]
        self.assertIn("!IsAcceptedBodyCurrent()", resume)
        self.assertIn("!Actions->BeginCanonicalAuthoredAction", resume)
        self.assertIn("!SourceMotion->SetExternalPacing(1.f)", resume)

if __name__ == "__main__":
    unittest.main()
