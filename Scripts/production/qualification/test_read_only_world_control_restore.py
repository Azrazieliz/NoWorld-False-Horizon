"""Portable call-path checks for authoritative, read-only World control restore."""
from pathlib import Path
import unittest

RUNTIME = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class ReadOnlyWorldControlRestoreTests(unittest.TestCase):
    def test_combat_recovery_never_replays_player_selection_writes(self):
        recovery = (RUNTIME / "OGGameCoreEncounterRecovery.cpp").read_text()
        restore = recovery.split("::RestoreOwnedNativeEncounter(", 1)[1].split("::CompleteNativeWorldRecovery(", 1)[0]
        self.assertIn('ReadEncounterRecoveryId(*Record,TEXT("controlled_entity_id"),Controlled)', restore)
        self.assertNotIn("SelectOwnedManifestation(", restore)
        self.assertNotIn("SelectRulerForWorld(", restore)
        self.assertNotIn("SaveWorldSelection(", restore)

    def test_canonical_control_projects_before_combat_recovery_without_user_write(self):
        session = (RUNTIME / "OGGate12RulerSessionSubsystem.cpp").read_text()
        bind = session.split("::BindExistingRuler(", 1)[1].split("::RefreshCanonicalProjections(", 1)[0]
        fresh = bind.split("BoundRulerId = CandidateOwner;", 1)[1]
        proof = fresh.split("RestoreOwnedNativeEncounter(", 1)[0]
        for exact in ("FOGGate12LocalRulerBootstrap::TryLoad(", "LocalRuler == BoundRulerId",
                      "FOGGate12LocalRulerBootstrap::ReadSelectableWorldManifestation(",
                      "SavedWorldSelection, Core->GetCanonicalWorldTick()", "!Row.bLocked",
                      "SelectedManifestationId = SavedWorldSelection"):
            self.assertIn(exact, proof)
        boot = (RUNTIME / "OGGate12LocalRulerBootstrap.cpp").read_text()
        admission = boot.split("::ReadDeployableWorldManifestation(", 1)[1]
        self.assertLess(admission.index("ValidateCurrentVersionAt(Store,Copy,WorldTick,OutError)"),
                        admission.index("Out = MoveTemp(Copy)"))
        for exact in ("CanCommandManifestation(RulerId,ManifestationId,WorldTick,NAME_None,Commandable,OutError)",
                      "Copy.ManifestationId != ManifestationId", "!Commandable", "Copy.IsLiveLifecycle()",
                      "Copy.ActiveVersionId.IsValid()", "Copy.AcquisitionWorldTick", "FOGGatheringDispatch::IsAssigned("):
            self.assertIn(exact, admission)
        self.assertNotIn("SaveWorldSelection(", fresh)
        selection = boot.split("::ReadSelectableWorldManifestation(", 1)[1]
        self.assertIn("Metadata.bLocked", selection)
        save = boot.split("::SaveWorldSelection(", 1)[1].split("bool FOGGate12LocalRulerBootstrap::Create(", 1)[0]
        self.assertLess(save.index("Store.BeginTransaction"), save.index("ReadSelectableWorldManifestation"))
        self.assertLess(save.index("ReadSelectableWorldManifestation"), save.index("Store.UpsertEntity"))
        physical = (RUNTIME / "OGFoundationWorldSimulationRuntime.cpp").read_text()
        self.assertIn("FOGGate12LocalRulerBootstrap::ReadDeployableWorldManifestation(", physical)
        self.assertNotIn("ReadSelectableWorldManifestation(", physical)
        self.assertNotIn("UpsertManifestationContextSelection(", fresh)
        restore = session.split("::TryRestoreLocalRuler(", 1)[1].split("::CreateLocalRuler(", 1)[0]
        self.assertNotIn("SelectedManifestationId =", restore)
