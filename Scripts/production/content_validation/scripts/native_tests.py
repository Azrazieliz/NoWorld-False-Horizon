#!/usr/bin/env python3
"""Plan or execute existing Unreal automation tests on a disposable precompiled local project."""
import argparse,json,subprocess,sys
from pathlib import Path
from validate import require
NAMES=[
'OfflineGame.Runtime.OptionalPackages.EmbeddedExternalTrustAndLeases',
'OfflineGame.Runtime.OptionalPackages.DependencyVersionsPhysicalIdentityAndOrder',
'OfflineGame.Runtime.OptionalPackages.FailedMountActivationAndUnmountRetainResidency',
'OfflineGame.Runtime.OptionalPackages.MissingAssetsAndHostReplacementPreserveLogicalState',
'OfflineGame.Runtime.OptionalPackages.NativeReceiptsVerifyBytesAndRejectImportedProvenance',
'OfflineGame.Runtime.OptionalPackages.NativeStorageMovePreservesReceiptAndFailedPersistence',
'OfflineGame.Runtime.OptionalPackages.DefinitionPublicationAndRollback',
'OfflineGame.Runtime.OptionalPackages.NonreentrantLifecycleAndFailedWithdrawalRecovery',
'OfflineGame.Runtime.OptionalPackages.VerifiedIndexControlsDirectAssetAccess',
'OfflineGame.Runtime.OptionalPackages.CompleteIndexClaimsPreventHiddenCollisions',
'OfflineGame.Runtime.OptionalPackages.AtomicDeactivationAndInactiveRetirement',
'OfflineGame.Runtime.OptionalPackages.TrustedDependencyReplacementAndIndependentActivation',
'OfflineGame.Runtime.OptionalPackages.ExactNativeDependencyCompatibility',
'OfflineGame.Runtime.OptionalPackages.CookedRegistryReferenceCoverage',
'OfflineGame.Runtime.OptionalPackages.RegisteredDefinitionConsumerClosure',
'OfflineGame.Combat.NativeAbility.ExclusiveAndSharedSkillComposition',
'OfflineGame.Combat.NativeAbility.CommittedConstitutionPreflightAndRecovery',
'OfflineGame.Combat.NativeAbility.CheckedOwnActionAndTurnClocks',
'OfflineGame.Combat.Mechanisms.SpecializedOwnerClockMigration',
'OfflineGame.Combat.NativeAbilities.ResourceCostsAreAtomicAndPerUnit',
'OfflineGame.Combat.NativeAbilities.ResourceOnlySkillSaturatesWithoutOverflow',
'OfflineGame.Combat.World.CommittedConstitutionAtStartImpactAndCompletion',
'OfflineGame.Combat.World.ExactRepresentableClockEndpoint',
'OfflineGame.World.Time.ExactRepresentableRationalEndpoints',
'OfflineGame.Core.Clock.DueActionConsequencesAreAtomic',
'OfflineGame.Foundation.Presentation.RiggedDiagnosticHumanoid',
'OfflineGame.Foundation.Presentation.NeutralCarrierAdmitsFirstAuthoredRig',
'OfflineGame.Combat.NativeCommands.IndependentRegisteredProvider',
'OfflineGame.World.Packages.CanonicalLocationMappings',
'OfflineGame.Definitions.Catalogs.PreserveExactNumbers',
'OfflineGame.Definitions.Catalogs.RejectAmbiguousOrMismatchedDocuments',
'OfflineGame.Definitions.Catalogs.PreserveOriginalSourceCalibration',
'OfflineGame.Gate12.Ruler.VisualAssetsExactVersionAndMissing2D',
'OfflineGame.Runtime.Packages.MinimumVersionsCyclesAndActivation',
'OfflineGame.Runtime.Packages.StorageMovePreservesExistingAndFailedPersistence',
'OfflineGame.Runtime.Recovery.ManualExportImportPreservesPreviousWorld',
'OfflineGame.Runtime.Sidecars.ProfileOrientationAndRecoveryCatalogStayOutsideWorldCausality',
'OfflineGame.Runtime.Management.ProtectedManifestationSurvivesBackupAndBlocksConvergenceUntilConfirmed',
'OfflineGame.WorldState.Project.TrainingSkillProvenanceAndReplay',
'OfflineGame.Progression.SkillLearningRequiresCausalSource',
'OfflineGame.Progression.GrandConvergence.PreservesSourcesAndCreatesGrandManifestation',
'OfflineGame.Progression.Character.RoutesFormsTranscendenceAndWorldExpressions',
'OfflineGame.Combat.Math.PositiveDefenseScientificPrecision',
'OfflineGame.Combat.Math.ApprovedNegativeDefenseExponential',
'OfflineGame.Combat.Math.NegativeDefenseDeterministicScientific',
'OfflineGame.Combat.Math.LargeNumberSingleRounding',
'OfflineGame.Combat.Math.ExtremeHitCritRepresentation',
'OfflineGame.Combat.NativeCommands.ExclusiveProviderRevalidatesAuthority',
'OfflineGame.Foundation.Character.Constitution.CanonicalCausalAnatomyAndCapabilities',
'OfflineGame.Foundation.Character.Constitution.CommittedReadStampAndRestore',
'OfflineGame.Foundation.Character.Constitution.RequiredNativeAuthorityDoesNotFallBack',
'OfflineGame.Foundation.Character.Constitution.CommittedQueryWithoutActor',
'OfflineGame.Foundation.WorldBody.ArrivalReopenAndReplayAreAtomic',
'OfflineGame.Foundation.WorldBody.ExternalStateAndPresenceInvalidateMotion',
'OfflineGame.Foundation.WorldBody.ForeignSubjectAndUncommittedEffectsAreRejected',
'OfflineGame.Foundation.WorldBody.CommittedConstitutionMovementAuthority',
'OfflineGame.Gacha.SharedLibrary.ExactIdentityVersionAndTicketClosure',
'OfflineGame.Foundation.Presentation.ExactCanonicalMetadataSelection',
'OfflineGame.Foundation.Presentation.BodyRigModularAndMissingOptionalPreserveCurrent',
'OfflineGame.Foundation.Presentation.CoreReleaseRestoresBaselineAndReleasesOptionalReferences',
'OfflineGame.Combat.Encounters.ReusableSourceFormationWithoutCharacterDependencies',
'OfflineGame.Combat.Persistence.ActualHealthSurvivesRestartAndVersionProjection',
'OfflineGame.Combat.Persistence.HealthRollbackStaleWritesAndPersistentDefeat',
'OfflineGame.Combat.Persistence.OnlyCanonicalLifeEpochAuthorizesRespawn',
'OfflineGame.Combat.Persistence.EqualHpDoesNotAuthorizeStaleEncounter',
'OfflineGame.Combat.Persistence.ExactSubProjectionHpSurvivesRestart',
'OfflineGame.Combat.Numeric.ExactHpAndContributionsBelowDisplayResolution',
'OfflineGame.Combat.Persistence.CanonicalInjuryReceiptAndRollback',
'OfflineGame.Persistence.TransactionFrameSurvivesChildSavepoints',
'OfflineGame.Inventory.EquipmentAndDurableVitalityAreAtomic',
'OfflineGame.Progression.Development.DurableCapacityWithoutHealing',
'OfflineGame.Animation.SharedScene.DifferentOriginalDurations',
'OfflineGame.Animation.SharedScene.InterruptionOwnership',
'OfflineGame.Combat.SharedEffects.BarriersAbsorbActualDamageAndReleaseTheirSlot',
'OfflineGame.Combat.Passives.CounterExecutesWithOwnedQueueProof',
'OfflineGame.Combat.Passives.RequiredReactionFailureRollsBackEntireRoot',
'OfflineGame.Combat.Math.ExactPersistentIntegerProducts',
'OfflineGame.Gacha.WidePersistentAcquisitionOrdinal',
'OfflineGame.DomainCore.Fusion.WideChronologyAndExhaustionRollback',
'OfflineGame.Persistence.ExactIntegerStorageClasses',
'OfflineGame.DomainCore.Durability.ExactAccumulationAndRestart']

def states(report):
    d=json.loads(report.read_text(encoding='utf-8-sig'));rows=d.get('tests',[])
    return {r.get('fullTestPath',r.get('testDisplayName')):r.get('state') for r in rows}
def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--editor',required=True);p.add_argument('--project',required=True);p.add_argument('--output',required=True);p.add_argument('--execute-local',action='store_true');p.add_argument('--disposable-project',action='store_true');args=p.parse_args()
    try:
        out=Path(args.output).resolve();project=Path(args.project).resolve();editor=Path(args.editor).resolve(); tests=NAMES
        commands=[]
        for i,name in enumerate(tests):
            target=out/f'{i+1:02d}'; argv=[str(editor),str(project),'-unattended','-nop4','-nosplash','-NullRHI','-NoSound','-stdout','-FullStdOutLogOutput',f'-ExecCmds=Automation RunTests {name}', '-TestExit=Automation Test Queue Empty',f'-ReportExportPath={target}',f'-abslog={target}/engine.log']
            commands.append((name,target,argv))
        if not args.execute_local:
            print(json.dumps({'status':'DRY_RUN_ONLY','commands':[x[2] for x in commands]},indent=2));return 0
        require(args.disposable_project,'explicit disposable-project attestation required');require(editor.is_file() and project.is_file(),'precompiled editor/project unavailable');require(not out.exists(),'refusing to overwrite previous reports');out.mkdir(parents=True)
        results=[]
        for name,target,argv in commands:
            target.mkdir();
            with (target/'console.log').open('w',encoding='utf-8') as log:
                proc=subprocess.run(argv,stdout=log,stderr=subprocess.STDOUT)
            report=target/'index.json'; observed=states(report).get(name) if report.is_file() else None
            passed=proc.returncode==0 and observed=='Success';results.append({'test':name,'exit':proc.returncode,'state':observed,'passed':passed})
        result={'status':'NATIVE_AUTOMATION_PASS' if all(r['passed'] for r in results) else 'NATIVE_AUTOMATION_NOT_PASSED','tests':results,'android_verified':False};(out/'summary.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result,indent=2));return 0 if all(r['passed'] for r in results) else 2
    except (OSError,ValueError) as e:print(json.dumps({'status':'ERROR','error':str(e)}),file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
