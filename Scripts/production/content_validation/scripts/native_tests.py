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
    from validate import decode_json
    data=decode_json(report.read_bytes().removeprefix(b'\xef\xbb\xbf'))
    observed={}
    require(isinstance(data,dict) and isinstance(data.get('tests'),list),'native report has no tests array')
    for row in data['tests']:
        name=row.get('fullTestPath',row.get('testDisplayName'))
        require(isinstance(name,str) and name and name not in observed,'unnamed or duplicate native test row')
        observed[name]=row.get('state')
    return observed


def checkout_identity(root, *, require_clean):
    def git(*args):
        return subprocess.check_output(['git','-C',str(root),*args],stderr=subprocess.STDOUT).decode('utf-8').strip()
    identity={'commit':git('rev-parse','HEAD'),'tree':git('rev-parse','HEAD^{tree}')}
    if require_clean:
        require(not git('status','--porcelain','--untracked-files=no'),'tracked checkout differs from the committed source')
        require(not git('ls-files','--others','--exclude-standard','Source'),'untracked native source may alter the compiled inventory')
    return identity


def full_command(editor,project,target):
    return [str(editor),str(project),'-unattended','-nop4','-nosplash','-NullRHI','-NoSound',
            '-stdout','-FullStdOutLogOutput','-ExecCmds=Automation RunTests OfflineGame',
            '-TestExit=Automation Test Queue Empty',f'-ReportExportPath={target}',f'-abslog={target}/engine.log']


def main():
    from validate import digest
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--editor',required=True)
    p.add_argument('--project',required=True)
    p.add_argument('--output',required=True)
    p.add_argument('--selection',choices=['complete','historical'],default='complete',
                   help='Complete current literal editor inventory by default; historical list is explicitly partial')
    p.add_argument('--module',type=Path,help='Exact precompiled editor module (default Binaries/Win64/UnrealEditor-OfflineGame.dll)')
    p.add_argument('--execute-local',action='store_true')
    p.add_argument('--disposable-project',action='store_true')
    args=p.parse_args()
    try:
        out=Path(args.output).resolve();project=Path(args.project).resolve();editor=Path(args.editor).resolve()
        root=project.parent
        if args.selection=='complete':
            sys.path.insert(0,str(Path(__file__).resolve().parents[3]))
            sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'qualification'))
            from unreal_module_preflight import editor_inventory, load_tracked_sources
            from verify_native_smoke_report import verify
            identity=checkout_identity(root,require_clean=True)
            inventory=editor_inventory(load_tracked_sources(root))
            require(inventory['simple'] or inventory['complex'],'no tracked literal editor test inventory')
            target=out/'complete'
            argv=full_command(editor,project,target)
            plan={'status':'DRY_RUN_ONLY','selection':'complete_editor_inventory','source':identity,
                  'inventory':inventory,'commands':[argv]}
            if not args.execute_local:
                print(json.dumps(plan,indent=2));return 0
            require(args.disposable_project,'explicit disposable-project attestation required')
            require(editor.is_file() and project.is_file(),'precompiled editor/project unavailable')
            module=(args.module or root/'Binaries/Win64/UnrealEditor-OfflineGame.dll').resolve()
            require(module.is_file(),'exact precompiled OfflineGame editor module unavailable')
            module_hash=digest(module)
            require(not out.exists(),'refusing to overwrite previous reports')
            target.mkdir(parents=True)
            with (out/'source_inventory.json').open('x',encoding='utf-8') as f:json.dump(plan,f,indent=2)
            with (target/'console.log').open('x',encoding='utf-8') as log:
                proc=subprocess.run(argv,stdout=log,stderr=subprocess.STDOUT)
            require(proc.returncode==0,'native editor exited unsuccessfully; retain console/report evidence')
            require(checkout_identity(root,require_clean=True)==identity and digest(module)==module_hash,
                    'checkout or compiled module changed during native qualification')
            report=target/'index.json'
            checked=verify(report,inventory=inventory)
            result={'status':'NATIVE_EDITOR_INVENTORY_PASS','source':identity,'module_sha256':module_hash,
                    'module_path':str(module),'report_sha256':digest(report),'report_verification':checked,
                    'compile_verified_by_this_runner':False,'android_verified':False}
        else:
            commands=[]
            for i,name in enumerate(NAMES):
                target=out/f'{i+1:02d}'
                argv=full_command(editor,project,target)
                argv[argv.index('-ExecCmds=Automation RunTests OfflineGame')]=f'-ExecCmds=Automation RunTests {name}'
                commands.append((name,target,argv))
            if not args.execute_local:
                print(json.dumps({'status':'DRY_RUN_ONLY','selection':'historical_partial',
                                  'commands':[x[2] for x in commands]},indent=2));return 0
            require(args.disposable_project,'explicit disposable-project attestation required')
            require(editor.is_file() and project.is_file(),'precompiled editor/project unavailable')
            require(not out.exists(),'refusing to overwrite previous reports');out.mkdir(parents=True)
            results=[]
            for name,target,argv in commands:
                target.mkdir()
                with (target/'console.log').open('x',encoding='utf-8') as log:
                    proc=subprocess.run(argv,stdout=log,stderr=subprocess.STDOUT)
                report=target/'index.json'; observed=states(report) if report.is_file() else {}
                passed=proc.returncode==0 and observed.get(name)=='Success' and all(v=='Success' for v in observed.values())
                results.append({'test':name,'exit':proc.returncode,'state':observed.get(name),'passed':passed})
            result={'status':'NATIVE_HISTORICAL_SELECTION_PASS' if all(r['passed'] for r in results)
                    else 'NATIVE_AUTOMATION_NOT_PASSED','selection':'historical_partial',
                    'tests':results,'android_verified':False}
        with (out/'summary.json').open('x',encoding='utf-8') as f:json.dump(result,f,indent=2);f.write('\n')
        print(json.dumps(result,indent=2))
        return 2 if result['status']=='NATIVE_AUTOMATION_NOT_PASSED' else 0
    except (OSError,ValueError,TypeError,KeyError,subprocess.CalledProcessError) as e:
        print(json.dumps({'status':'ERROR','error':str(e)}),file=sys.stderr);return 2

if __name__=='__main__':raise SystemExit(main())
