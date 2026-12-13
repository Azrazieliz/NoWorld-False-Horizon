from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Characters/OGCharacterConstitution.cpp"


class ConstitutionActiveVersionChronologyTests(unittest.TestCase):
    def test_scoped_body_qualifies_acquisition_and_both_lifetime_version_producers(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        progression = ROOT / "Source/OfflineGame/Private/Progression/OGCharacterProgressionService.cpp"
        proof = progression.read_text(encoding="utf-8").split("::ValidateCurrentVersionAt(", 1)[1]
        self.assertIn("!Copy.IsLiveLifecycle()", proof)
        self.assertIn("Copy.AcquisitionWorldTick>Tick", proof)
        self.assertIn('Copy.ManifestationId,TEXT("character.version_transition"),false,1', proof)
        self.assertIn("LatestVersion[0].WorldTick>Tick", proof)
        self.assertIn("ListCharacterConvergencesByIdentity(Copy.IdentityId,Convergences,Error)", proof)
        self.assertIn("Row.ResultManifestationId==Copy.ManifestationId && Row.WorldTick>Tick", proof)
        self.assertIn("AsOfWorldTick.IsSet() && Physical.bHasManifestation", cpp)
        self.assertLess(cpp.index("ValidateCurrentVersionAt(Store,Physical.Manifestation"),
                        cpp.index("UOGSystemBindingComponent::ResolveCanonicalProfile("))

    def test_native_receiver_prepares_the_same_exact_body_and_claims_as_refresh(self):
        cpp = SOURCE.read_text(encoding="utf-8")
        prepare = cpp.split("::PrepareDefinition_Implementation(", 1)[1]
        prepare = prepare.split("::ActivateDefinition_Implementation(", 1)[0]
        observe = prepare.index("Runtime->GetCanonicalWorldTick()")
        body = prepare.index("ValidateCurrentVersionAt(*Store,Physical.Manifestation,Tick,Error)")
        evaluate = prepare.index("Evaluate(Physical,Projection,Error,&Observer,TOptional<int64>(Tick),Store)")
        publish = prepare.index("Prepared=Definition")
        self.assertEqual(sorted([observe, body, evaluate, publish]), [observe, body, evaluate, publish])

    def test_exact_owned_kit_does_not_resolve_from_a_future_version(self):
        core = ROOT / "Source/OfflineGame/Private/Runtime/OGGameCoreSubsystem.cpp"
        kit = core.read_text(encoding="utf-8").split("::ReadOwnedCharacterSkills(", 1)[1]
        kit = kit.split("::StartOwnedMechanismEncounter(", 1)[0]
        self.assertLess(kit.index("ValidateCurrentVersionAt(*Store,Record,Tick,OutError)"),
                        kit.index("FOGCharacterEffectiveKit::Resolve("))
        shared = (ROOT / "Source/OfflineGame/Private/Characters/OGCharacterEffectiveKit.cpp").read_text()
        resolve = shared.split("FOGCharacterEffectiveKit::Resolve(", 1)[1]
        self.assertIn("Physical.Manifestation.ManifestationId!=Entity", resolve)
        self.assertLess(resolve.index("ValidateCurrentVersionAt(Store,Physical.Manifestation,Tick,Error)"),
                        resolve.index("UOGCharacterGameplayDefinition::ResolveInstalledKit("))
