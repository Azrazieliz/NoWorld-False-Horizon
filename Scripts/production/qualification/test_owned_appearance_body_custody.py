"""Source-only assertions for the canonical acquired-body appearance boundary."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = (ROOT / "Source/OfflineGame/Private/Characters/OGCharacterAppearanceComponent.cpp").read_text()


def section(name, after):
    return SOURCE.split(f"UOGCharacterAppearanceComponent::{name}(", 1)[1].split(
        f"UOGCharacterAppearanceComponent::{after}(", 1)[0]


class OwnedAppearanceCustodyTests(unittest.TestCase):
    def test_selected_body_is_committed_acquired_exact_and_typed(self):
        proof = section("ReadLiveCanonicalBody", "ReadCanonicalWardrobe")
        for token in ("Store->IsWriteTransactionActive()", 'Kind != TEXT("character_manifestation")',
                      "CanCommandManifestation(Binding.Ruler,Binding.Manifestation,WorldTick,NAME_None,Commandable,Error)",
                      "Record.ManifestationId != Binding.Manifestation", "!Commandable", "Record.IdentityId != Binding.Identity",
                      "Record.ActiveVersionId != Binding.Version", "!Record.IsLiveLifecycle()",
                      "Record.AcquisitionWorldTick > WorldTick"):
            self.assertIn(token, proof)
        self.assertIn("Store->TryReadEntity(Binding.Manifestation", proof)
        self.assertIn("ValidateCurrentVersionAt(*Store,Record,WorldTick,Error)", proof)

    def test_native_owned_asset_resolution_and_refresh_share_the_same_body_proof(self):
        bind = section("BindOwnedManifestation", "ReleaseOwnedManifestation")
        self.assertLess(bind.index("ReadLiveCanonicalBody"), bind.index("FindDefinition("))
        wardrobe = section("ReadCanonicalWardrobe", "BindOwnedManifestation")
        self.assertLess(wardrobe.index("ReadLiveCanonicalBody"), wardrobe.index("TryReadManifestationPresentationState"))
        self.assertLess(wardrobe.index("Presentation.UpdatedWorldTick>Core->GetCanonicalWorldTick()"),
                        wardrobe.index("FJsonSerializer::Deserialize"))
        active = section("MatchesOwnedManifestation", "InstallAppearance")
        self.assertIn("ReadCanonicalWardrobe(OwnedBinding", active)


class ExceptionalOwnedBodyCustodyTests(unittest.TestCase):
    def test_luminous_projection_and_wardrobe_share_live_acquired_proof(self):
        source = (ROOT / "Source/OfflineGame/Private/Koikatsu/OGLuminousV3PlayableCharacter.cpp").read_text()
        proof = source.split("::ReadLiveOwnedBody(", 1)[1].split("::IsBoundToOwnedLuminousCombatUnit(", 1)[0]
        self.assertIn('Kind!=TEXT("character_manifestation")', proof)
        self.assertIn("Store->IsWriteTransactionActive()", proof)
        self.assertIn("Copy.ActiveVersionId!=Version", proof)
        self.assertIn("Copy.AcquisitionWorldTick>Core->GetCanonicalWorldTick()", proof)
        self.assertIn("ValidateCurrentVersionAt(*Store,Copy,Core->GetCanonicalWorldTick(),Error)", proof)
        wardrobe = source.split("::RestoreCanonicalWardrobe(", 1)[1].split("::SetLuminousWardrobe(", 1)[0]
        self.assertLess(wardrobe.index("Projection.Presentation.UpdatedWorldTick>Core->GetCanonicalWorldTick()"),
                        wardrobe.index("CurrentWardrobe = Saved"))
        authority, context = source.split("::IsBoundToOwnedLuminousCombatUnit(", 1)[1].split(
            "::ResolveCanonicalControlledContext(", 1)
        self.assertIn("ReadLiveOwnedBody(Ruler,Manifestation,BoundOwnedIdentity,Version", authority)
        self.assertIn("ReadLiveOwnedBody(BoundOwnedRuler,BoundOwnedManifestation", context)
        bind = source.split("::BindOwnedWorldCharacter_Implementation(", 1)[1].split("::BeginPlay(", 1)[0]
        self.assertLess(bind.index("ReadLiveOwnedBody"), bind.index("BindCanonicalCharacter"))
        self.assertGreater(bind.rindex("ReadLiveOwnedBody"), bind.index("BindActualNativeParticipant"))


class FlightPresentationAuthorityTests(unittest.TestCase):
    def test_both_character_adapters_require_real_flight_not_stock_physics_mode(self):
        world = (ROOT / "Source/OfflineGame/Private/World/OGStartingRegionPresentation.cpp").read_text()
        proof = world.split("::HasAuthoredFlightPresentation(", 1)[1].split("::BeginFlight(", 1)[0]
        self.assertIn("Movement->IsFlying()", proof)
        self.assertIn("TraversalCapabilities->GetTraversalMode() == EOGTraversalMode::Flying", proof)
        self.assertIn("TraversalCapabilities->CanCommandCurrentMode()", proof)
        ordinary = (ROOT / "Source/OfflineGame/Private/Characters/OGContentCharacterActors.cpp").read_text()
        exceptional = (ROOT / "Source/OfflineGame/Private/Koikatsu/OGLuminousV3PlayableCharacter.cpp").read_text()
        self.assertIn("if (HasAuthoredFlightPresentation()) Action", ordinary)
        traversal = exceptional.split("::UpdateNativeMotionFromTraversal(", 1)[1]
        self.assertIn("if (HasAuthoredFlightPresentation())", traversal)
        self.assertIn("Climbing/recovery cannot trigger the exact takeoff.", traversal)


class CrossSystemMovementAuthorityTests(unittest.TestCase):
    def test_sky_palette_uses_same_actual_flight_as_character_motion(self):
        ui = (ROOT / "Source/OfflineGame/Private/UI/OGReactiveUiSubsystem.cpp").read_text()
        context = ui.split("const FName BeforeMovement", 1)[1].split("bStyleDirty|=BeforeMovement", 1)[0]
        self.assertIn("WorldBody->HasAuthoredFlightPresentation()", context)
        self.assertNotIn("MOVE_Flying", context)

    def test_prospective_dive_requires_same_swim_custody_as_continued_dive(self):
        startup = (ROOT / "Source/OfflineGame/Private/World/OGStartingRegionPresentation.cpp").read_text()
        dive = startup.split("::SetDiving(", 1)[1].split("::TryBoardCarrier(", 1)[0]
        self.assertIn("CanCommandMode(EOGTraversalMode::Diving)", dive)
        self.assertIn("GetTraversalMode() == Desired", dive)
        runtime = (ROOT / "Source/OfflineGame/Private/World/OGTraversalFramework.cpp").read_text()
        self.assertIn("Mode != EOGTraversalMode::Diving || HasCapability(FOGTraversalCapabilityIds::Swim)", runtime)
        self.assertIn("bCanonicalConstitutionRequired && !CanCommandMode(NewMode)", runtime)


class OwnedWorldEmoteAuthorityTests(unittest.TestCase):
    def test_world_emote_uses_exact_appearance_controller_and_live_exceptional_binding(self):
        ordinary = (ROOT / "Source/OfflineGame/Private/Characters/OGContentCharacterActors.cpp").read_text()
        emote = ordinary.split("::ListWorldEmotes(", 1)[1]
        self.assertIn("Appearance->GetMotionController()", emote)
        self.assertIn("Appearance->PlaySemanticAction", emote)
        self.assertNotIn("FindComponentByClass<UOGSharedMotionControllerComponent>", emote)
        legacy = (ROOT / "Source/OfflineGame/Private/Koikatsu/OGLuminousLegacyEmoteProvider.cpp").read_text()
        self.assertIn("IsBoundToOwnedLuminousCombatUnit", legacy)
        original = (ROOT / "Source/OfflineGame/Private/Koikatsu/OGLuminousV3PlayableCharacter.cpp").read_text()
        producer = original.split("::PlayGate09AuthoredEmote(", 1)[1]
        self.assertIn("IsIsolatedWardrobeQAContext() ||", producer)
        self.assertLess(producer.index("if (!OwnsPlayback())"), producer.index("ResolveSharedMotion("))
        self.assertIn("Owned Version changed during authored emote resolution.", producer)
        self.assertLess(producer.index("LoadObject<UAnimSequence>(nullptr, Paths[Index])"),
                        producer.index("Owned Version changed during authored emote loading."))


class OwnedPresentationExpiryTests(unittest.TestCase):
    def test_expiry_stops_only_its_original_playback_and_does_not_flush_combat(self):
        controller = (ROOT / "Source/OfflineGame/Public/Animation/OGSharedMotionControllerComponent.h").read_text()
        private = controller.split("\nprivate:", 1)[1]
        self.assertIn("friend class AOGContentPlayableCharacter;", private)
        self.assertIn("friend class AOGLuminousV3PlayableCharacter;", private)
        self.assertIn("void StopOwnedPresentationAction(uint64 ExpectedGeneration);", private)
        ordinary = (ROOT / "Source/OfflineGame/Private/Characters/OGContentCharacterActors.cpp").read_text()
        self.assertIn("StopOwnedPresentationAction(FallbackFlightPlaybackGeneration.GetValue())", ordinary)
        luminous = (ROOT / "Source/OfflineGame/Private/Koikatsu/OGLuminousV3PlayableCharacter.cpp").read_text()
        owned, stop = luminous.split("::OwnsPresentationPlayback(", 1)[1].split(
            "::StopPresentationPlayback(", 1)
        self.assertIn("Playback.ControllerGeneration", owned)
        self.assertIn("NativeClipGeneration != Playback.NativeGeneration", owned)
        self.assertIn("Instance->GetCurrentAsset() == CurrentNativeClip.Get()", owned)
        stop = stop.split("::PlayResolvedTraversal(", 1)[0]
        self.assertIn("if (!OwnsPresentationPlayback(Playback)) return;", stop)
        self.assertIn("StopOwnedPresentationAction(Playback.ControllerGeneration)", stop)
        self.assertIn("StopPresentationPlayback(EmotePlayback)", stop)
        self.assertNotIn("->StopAction()", stop)
        tick = luminous.split("::Tick(", 1)[1].split("if (bRunNonPersistentWardrobeQACycle", 1)[0]
        shared = tick.split("if (bSharedActionPlaying)", 1)[1]
        self.assertIn("OwnsPresentationPlayback(SharedGameplayPlayback)", shared)
        self.assertIn("StopPresentationPlayback(SharedGameplayPlayback)", shared)
        self.assertNotIn("->StopAction()", shared)
        traversal = luminous.split("::UpdateNativeMotionFromTraversal(", 1)[1]
        self.assertIn("GetActiveCombatReceipt().IsValid() || SharedMotionController->IsSceneTimeLocked()", traversal)


class OwnedCombatVisualAuthorityTests(unittest.TestCase):
    def test_action_and_reaction_require_the_current_owned_body_and_exact_controller(self):
        binding = (ROOT / "Source/OfflineGame/Private/Combat/OGCanonicalCombatActorBindingComponent.cpp").read_text()
        proof = binding.split("bool CanPresentOnCurrentCombatBody(", 1)[1].split(
            "UOGSharedMotionControllerComponent* ResolveCombatPresentationMotion(", 1)[0]
        self.assertIn("OwnedBody->MatchesOwnedCombatBody(", proof)
        self.assertIn("Core.GetOwnedBattleRulerId(), Unit.UnitEntityId, Unit.SkillSet.CurrentForm", proof)
        resolver = binding.split("UOGSharedMotionControllerComponent* ResolveCombatPresentationMotion(", 1)[1].split(
            "::HandleNativeAction(", 1)[0]
        self.assertIn("return Appearance->GetMotionController();", resolver)
        self.assertIn("return Owner.FindComponentByClass<UOGSharedMotionControllerComponent>();", resolver)
        action, reaction = binding.split("::HandleNativeAction(", 1)[1].split("::HandleCommittedState(", 1)
        self.assertLess(action.index("CanPresentOnCurrentCombatBody"), action.index("SetActorRotation"))
        self.assertLess(reaction.index("CanPresentOnCurrentCombatBody"), reaction.index("RegisterCanonicalCombatImpact"))
        for path in (action, reaction):
            self.assertIn("ResolveCombatPresentationMotion(*GetOwner())", path)
        ordinary = (ROOT / "Source/OfflineGame/Private/Characters/OGContentCharacterActors.cpp").read_text()
        fallback = ordinary.split("::HandleResolvedCombatAction(", 1)[1].split("::Tick(", 1)[0]
        self.assertIn("Unit->IdentityId != BoundIdentity", fallback)
        self.assertIn("Unit->SkillSet.CurrentForm != BoundVersion", fallback)


if __name__ == "__main__":
    unittest.main()
