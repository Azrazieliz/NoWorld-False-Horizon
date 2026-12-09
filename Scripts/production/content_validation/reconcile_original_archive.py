#!/usr/bin/env python3
"""Reconcile the original NoWorld validation archive with the native contract.

This is an offline engineering tool, not a content installer. It cannot grant
native trust, mount content, run Unreal, touch a phone, or modify a real save.
The original archive remains immutable. Output must be a new directory.
"""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import shutil
import stat
import subprocess
import sys
import tempfile
import zipfile

ORIGINAL_SHA = '4048c57708f2a529688e894a068ce06571844865af403d79e62983f8b29e2073'
HISTORICAL = 'bdfe426b6b8852dbc6dd7ca033cc11f9b501ea12'
SOURCE = '7cccfc9104758ff912743d5ec568b2a387abea3a'
TREE = '5fd12b00f789914f461e6e9de12a9ab6d8fbd4ee'
ARCHIVE_ROOT = 'NoWorld_Content_Update_Validation_Kit'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def extract(archive, root):
    require(digest(archive) == ORIGINAL_SHA, 'Original archive SHA256 mismatch')
    with zipfile.ZipFile(archive) as z:
        seen = set()
        for entry in z.infolist():
            name = PurePosixPath(entry.filename)
            require(not name.is_absolute() and name.parts[0] == ARCHIVE_ROOT and
                    len(name.parts) > 1 and '..' not in name.parts and
                    '\\' not in entry.filename and ':' not in entry.filename and
                    not stat.S_ISLNK(entry.external_attr >> 16), 'Unsafe archive member')
            relative = Path(*name.parts[1:])
            require(str(relative).casefold() not in seen, 'Duplicate archive member')
            seen.add(str(relative).casefold())
            target = root / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            with target.open('xb') as f:
                f.write(z.read(entry))
    expected = {}
    for line in (root / 'SHA256SUMS.txt').read_text(encoding='utf-8').splitlines():
        sha, name = line.split('  ', 1)
        expected[name] = sha
    actual = {p.relative_to(root).as_posix(): digest(p) for p in root.rglob('*')
              if p.is_file() and p.name != 'SHA256SUMS.txt'}
    require(actual == expected, 'Original per-file digest or inventory mismatch')
    require(len(actual) == 71, 'Unexpected original archive size')


def edit(root, name, old, new):
    p = root / name
    content = p.read_text(encoding='utf-8')
    require(content.count(old) == 1, 'Expected one source anchor in ' + name + ': ' + old[:80])
    p.write_text(content.replace(old, new), encoding='utf-8', newline='\n')


def reconcile(root):
    v = 'scripts/validate.py'
    edit(root, v, "PIN = '" + HISTORICAL + "'", "PIN = '" + SOURCE + "'")
    edit(root, v, 'def content_key(row):', '''def package_dependencies(rows, owner):
    """Normalize only fields authenticated/enforced by the native package receipt."""
    result=[]
    for row in array(rows,'package dependencies'):
        obj(row,'package dependency'); dep=row.get('package_id'); minimum=row.get('minimum_version')
        require(cid(dep) and dep!=owner and integer(minimum),'invalid/self package dependency')
        edge={'package_id':dep,'minimum_version':minimum}
        if 'exact_version' in row:
            require(integer(row['exact_version'],minimum),'invalid exact dependency version')
            edge['exact_version']=row['exact_version']
        if 'exact_content_hash' in row:
            value=row['exact_content_hash']
            require(isinstance(value,str) and re.fullmatch(r'sha256:[0-9a-fA-F]{64}',value),'invalid exact dependency hash')
            edge['exact_content_hash']=value.lower()
        result.append(edge)
    no_dupes((r['package_id'] for r in result),'package dependency')
    return sorted(result,key=lambda r:r['package_id'])

def check_dependency_pins(declarations,versions,hashes):
    for rows in declarations.values():
        for edge in rows:
            dep=edge['package_id']
            if 'exact_version' in edge:
                require(versions.get(dep)==edge['exact_version'],'exact dependency revision unavailable: '+dep)
            if 'exact_content_hash' in edge:
                require('sha256:'+hashes.get(dep,'')==edge['exact_content_hash'],'exact dependency artifact unavailable: '+dep)

def content_key(row):''')
    edit(root, v, 'versions={}; p_edges={}; by_id={};', 'versions={}; p_edges={}; declarations={}; by_id={};')
    edit(root, v, "        p_edges[pid]=edge_list(p.get('dependencies',[]),'package_id',lambda r:r.get('package_id') if cid(r.get('package_id')) else None,'package')\n        mf=safe_file(root,p['manifest']); bundles,regions=manifest(read_json(mf));require(sha(p.get('manifest_sha256')) and digest(mf)==p['manifest_sha256'],'manifest byte hash mismatch')", '''        mf=safe_file(root,p['manifest']); native=read_json(mf);bundles,regions=manifest(native);require(sha(p.get('manifest_sha256')) and digest(mf)==p['manifest_sha256'],'manifest byte hash mismatch')
        declared=package_dependencies(native.get('dependencies',[]),pid)
        require(declared==package_dependencies(p.get('dependencies',[]),pid),'native manifest/plan dependency mismatch')
        declarations[pid]=declared
        p_edges[pid]=[(r['package_id'],r['minimum_version']) for r in declared]''')
    edit(root, v, "    order=topo(versions,p_edges,'package');topo(b_versions,b_edges,'bundle');topo(d_versions,d_edges,'definition')", "    order=topo(versions,p_edges,'package');topo(b_versions,b_edges,'bundle');topo(d_versions,d_edges,'definition')\n    check_dependency_pins(declarations,versions,{pid:row['sha256'] for pid,row in by_id.items()})")
    edit(root, 'scripts/generate_fixtures.py', 'dict(definition_bundles=bundles,world_regions=regions)', 'dict(definition_bundles=bundles,world_regions=regions,dependencies=deps)')
    test = 'tests/test_kit.py'
    edit(root, test, "    def test_old_dependency(self):self.plan['packages'][1]['dependencies'][0]['minimum_version']=2;self.reject('outdated package')\n    def test_package_cycle(self):self.plan['packages'][0]['dependencies']=[{'package_id':CHAR,'minimum_version':1}];self.reject('dependency cycle')", '''    def set_dependencies(self,index,rows):
        self.plan['packages'][index]['dependencies']=copy.deepcopy(rows)
        self.change_file(index,'manifest',lambda m:m.update(dependencies=rows))
    def test_old_dependency(self):self.set_dependencies(1,[{'package_id':SHARED,'minimum_version':2}]);self.reject('outdated package')
    def test_package_cycle(self):self.set_dependencies(0,[{'package_id':CHAR,'minimum_version':1}]);self.reject('dependency cycle')
    def test_plan_cannot_override_trusted_dependencies(self):
        self.plan['packages'][1]['dependencies']=[];self.reject('manifest/plan dependency mismatch')
    def test_exact_native_dependency_version(self):
        self.set_dependencies(1,[{'package_id':SHARED,'minimum_version':1,'exact_version':1}])
        self.assertEqual(validate_plan(self.path)['status'],'OFFLINE_FIXTURE_PREFLIGHT_PASS')
        self.plan['packages'][0]['version']=2;self.reject('exact dependency revision unavailable')
    def test_exact_native_dependency_hash(self):
        h=self.plan['packages'][0]['sha256']
        self.set_dependencies(1,[{'package_id':SHARED,'minimum_version':1,'exact_content_hash':'sha256:'+h.upper()}])
        self.assertEqual(validate_plan(self.path)['status'],'OFFLINE_FIXTURE_PREFLIGHT_PASS')
        self.set_dependencies(1,[{'package_id':SHARED,'minimum_version':1,'exact_content_hash':'sha256:'+'0'*64}])
        self.reject('exact dependency artifact unavailable')
    def test_invalid_exact_native_dependency(self):
        self.set_dependencies(1,[{'package_id':SHARED,'minimum_version':2,'exact_version':1}]);self.reject('invalid exact dependency version')
    def test_invalid_native_dependency_hash(self):
        self.set_dependencies(1,[{'package_id':SHARED,'minimum_version':1,'exact_content_hash':'bad'}]);self.reject('invalid exact dependency hash')''')
    edit(root, test, "    def test_unrelated_asset_access(self):self.plan['packages'][1]['dependencies']=[];self.reject('outside package closure')", "    def test_unrelated_asset_access(self):self.set_dependencies(1,[]);self.reject('outside package closure')")
    model = 'scripts/lifecycle_model.py'
    edit(root, model, 'from validate import require,topo', 'from validate import require,topo,package_dependencies,check_dependency_pins')
    edit(root, model, "        require(pid not in self.mounted and (old is None or old[2]==0),'release, unmount and deactivate before replacement')", "        affected=self.affected(pid)\n        require(all(x not in self.mounted and (self.record(x) is None or not self.record(x)[2]) for x in affected),'release, unmount and deactivate before replacement')\n        package_dependencies(p.get('dependencies',[]),pid)")
    edit(root, model, "        collect(pid);return topo(nodes,edges,'package')", '''        collect(pid)
        declarations={x:package_dependencies(self.catalog[x].get('dependencies',[]),x) for x in nodes}
        for x in nodes:
            require(edges[x]==[(r['package_id'],r['minimum_version']) for r in declarations[x]],'untrusted dependency graph')
        order=topo(nodes,edges,'package')
        check_dependency_pins(declarations,nodes,{x:self.record(x)[1] for x in nodes})
        return order''')
    edit(root, model, "    def deactivate(self,pid):\n        require(pid not in self.mounted,'model safe-boundary requirement: unmount first')\n        with self.db:\n            for x in self.catalog:\n                if pid in self.closure(x):self.db.execute('UPDATE content_packages SET activated=0 WHERE package_id=?',(x,))", '''    def affected(self,pid):
        result={pid};todo=[pid]
        while todo:
            for (parent,) in self.db.execute('SELECT package_id FROM package_dependencies WHERE dependency_package_id=?',(todo.pop(),)):
                if parent not in result:result.add(parent);todo.append(parent)
        return result
    def deactivate(self,pid,fail_withdraw=False):
        affected=self.affected(pid)
        require(not any(affected.intersection(cl) for cl in self.leases.values()),'outstanding lease')
        with self.db:
            for x in affected:self.db.execute('UPDATE content_packages SET activated=0 WHERE package_id=?',(x,))
            if fail_withdraw:raise ValueError('injected withdrawal failure')
        # Logical transition does not imply physical removal of bytes.
    def retire_inactive(self,pid,fail_unmount=None):
        affected=self.affected(pid)
        require(not any(self.record(x) and self.record(x)[2] for x in affected),'deactivate before retirement')
        require(not any(affected.intersection(cl) for cl in self.leases.values()),'outstanding lease')
        for x in reversed(list(self.mounted)):
            if x in affected:self.unmount(x,x==fail_unmount)''')
    edit(root, test, '    def test_rollback_to_exact_old_revision(self):', '''    def test_deactivate_then_retire_dependency_closure(self):
        self.init();a=self.m.acquire(CHAR);b=self.m.acquire(WORLD)
        with self.assertRaisesRegex(Rejected,'outstanding lease'):self.m.deactivate(SHARED)
        self.m.release(a)
        with self.assertRaisesRegex(ValueError,'withdrawal failure'):self.m.deactivate(SHARED,True)
        self.assertEqual(self.m.record(CHAR)[2],1)
        self.m.deactivate(SHARED)
        self.assertEqual(self.m.record(CHAR)[2],0);self.assertEqual(self.m.record(SHARED)[2],0)
        self.assertIn(CHAR,self.m.mounted);self.assertEqual(self.m.record(WORLD)[2],1)
        with self.assertRaisesRegex(Rejected,'physical unload failed'):self.m.retire_inactive(SHARED,CHAR)
        self.assertIn(CHAR,self.m.mounted);self.assertIn(SHARED,self.m.mounted)
        self.m.retire_inactive(SHARED);self.assertNotIn(CHAR,self.m.mounted);self.assertNotIn(SHARED,self.m.mounted)
        self.assertEqual(self.m.trace[-2:],[('unmount',CHAR),('unmount',SHARED)])
        self.assertIn(WORLD,self.m.mounted);self.m.release(b);self.assertPreserved()
    def test_reference_model_rejects_imported_graph(self):
        self.init();self.m.db.execute('DELETE FROM package_dependencies WHERE package_id=?',(CHAR,));self.m.db.commit()
        with self.assertRaisesRegex(Rejected,'untrusted dependency graph'):self.m.acquire(CHAR)
        self.assertFalse(self.m.mounted);self.assertPreserved()
    def test_rollback_to_exact_old_revision(self):''')
    edit(root, 'scripts/native_tests.py', "'OfflineGame.World.Packages.CanonicalLocationMappings',", ''''OfflineGame.Runtime.OptionalPackages.VerifiedIndexControlsDirectAssetAccess',
'OfflineGame.Runtime.OptionalPackages.CompleteIndexClaimsPreventHiddenCollisions',
'OfflineGame.Runtime.OptionalPackages.AtomicDeactivationAndInactiveRetirement',
'OfflineGame.Runtime.OptionalPackages.TrustedDependencyReplacementAndIndependentActivation',
'OfflineGame.Runtime.OptionalPackages.ExactNativeDependencyCompatibility',
'OfflineGame.World.Packages.CanonicalLocationMappings',''')
    edit(root, 'scripts/make_native_scenario.py', "require(r1[a.character_package]['dependencies']==[{'package_id':shared[0]['package_id'],'minimum_version':1}],'fixture character must depend on shared revision >=1');", "require(len(r1[a.character_package]['dependencies'])==1 and r1[a.character_package]['dependencies'][0]['package_id']==shared[0]['package_id'],'fixture character must depend on the exact shared package');")
    native='native/NoWorldContentUpdateRealPakTests.cpp'
    edit(root,native,'''    { FString Uri;return Provider.InstallVerifiedPak(Store,P.Expected,P.Pak,Uri,Error); }
    bool Deactivate(const FKitPak& P,FString& Error)
    {
        // Initial withdrawal may fail because its own definition UObjects remain loaded.
        // Never discard tracked residency. Allow GC and retry once.
        if (!Host->Unmount(P.Expected.PackageId,Error))
        { CollectGarbage(RF_NoFlags); if (!Host->Unmount(P.Expected.PackageId,Error)) return false; }
        return FOGPackageManagerService(Store).DeactivatePackage(P.Expected.PackageId,Error);
    }''','''    {
        FString Uri;
        return Host->RetireInactive(P.Expected.PackageId,Error) &&
            Provider.InstallVerifiedPak(Store,P.Expected,P.Pak,Uri,Error);
    }
    bool Deactivate(const FKitPak& P,FString& Error)
    {
        if (!Host->Deactivate(P.Expected.PackageId,Error)) return false;
        if (!Host->RetireInactive(P.Expected.PackageId,Error))
        { CollectGarbage(RF_NoFlags); if (!Host->RetireInactive(P.Expected.PackageId,Error)) return false; }
        return true;
    }
    bool Restore(const FKitPak& P,FString& Error)
    {
        FString Uri;
        return Host->RetireInactive(P.Expected.PackageId,Error) &&
            Provider.RestoreVerifiedRevision(Store,P.Expected,Uri,Error);
    }''')
    edit(root,native,'auto& H=*R->Host;FOGPackageManagerService M(R->Store);','auto& H=*R->Host;')
    edit(root,native,'''        FOGPackageDependencyRecord Edge;Edge.PackageId=C1.Expected.PackageId;Edge.DependencyPackageId=S.Expected.PackageId;Edge.MinimumVersion=1;
        if (!Step(TEXT("Set package edge"),M.SetDependency(Edge,Error)) ||
            !Step(TEXT("Acquire character v1"),H.Acquire(C1.Expected.PackageId,CharacterLease,Error)) ||''','''        // The native receipt's exact manifest installs the dependency graph.
        // Never inject a second canonical edge from test-owned metadata.
        if (!Step(TEXT("Acquire character v1"),H.Acquire(C1.Expected.PackageId,CharacterLease,Error)) ||
            !Step(TEXT("Shared dependency actually mounted"),H.IsMounted(S.Expected.PackageId)) ||''')
    edit(root,native,'!Step(TEXT("Restore trusted char v1"),R->Install(C1,Error))','!Step(TEXT("Restore retained trusted char v1"),R->Restore(C1,Error))')
    edit(root,native,'!Step(TEXT("Restore trusted territory v1"),R->Install(W1,Error))','!Step(TEXT("Restore retained trusted territory v1"),R->Restore(W1,Error))')
    # Preserve the old provenance inventory; verify both immutable source trees.
    edit(root,'scripts/source_verify.py',"    require(git(repo,'rev-parse',PIN+'^{commit}')==PIN,'pinned commit not present')","    require(git(repo,'rev-parse',PIN+'^{commit}')==PIN,'current pinned commit not present')\n    require(git(repo,'rev-parse',PIN+'^{tree}')=='"+TREE+"','current pinned tree differs')\n    historical=evidence['commit']\n    require(git(repo,'rev-parse',historical+'^{commit}')==historical,'historical kit source commit not present')")
    edit(root,'scripts/source_verify.py',"actual=git(repo,'rev-parse',PIN+':'+path)","actual=git(repo,'rev-parse',historical+':'+path)")
    edit(root,'scripts/source_verify.py',"'commit':PIN,'blob_count'","'commit':PIN,'historical_commit':historical,'historical_blob_count'")
    # The original documents and logs are historical evidence, not current guidance.
    # Mark them explicitly and provide a current normative overlay for all changed operations.
    for name in ('README.md','docs/CONTRACTS.md','docs/COOK_AND_PACKAGE.md','docs/ANDROID_ACCEPTANCE.md','evidence/LOCAL_REPORT.md'):
        p=root/name; old=p.read_text(encoding='utf-8')
        banner=('> **Historical baseline with current reconciliation overlay.** Read `docs/RECONCILIATION_20261209.md` '
                'at the kit root (or `RECONCILIATION_20261209.md` in docs) first. Its trusted manifest, lifecycle, '
                'revision and provenance instructions supersede all conflicting operations below. '
                'The original evidence remains tied to '+HISTORICAL+'.\n\n')
        p.write_text(banner+old,encoding='utf-8',newline='\n')
    readme='README.md'
    edit(root,readme,'The two native manifest keys in each `manifest.json` are real branch keys;', 'The three native manifest keys in each `manifest.json` are the current branch keys;')
    contract='docs/CONTRACTS.md'
    edit(root,contract,'A failed register restores the prior receipt and cleans the failed artifact.', 'A failed canonical registration retains the verified candidate and preserves the previous canonical revision. Interrupted repair/relocation may retain both native-authorized paths until successful recovery.')
    edit(root,contract,'The native parser reads `definition_bundles` and `world_regions` when present.', 'The native parser reads `dependencies`, `definition_bundles` and `world_regions` when present.')
    edit(root,contract,'{"definition_bundles":["/Game/NoWorld/Packages/Validation/Character/Bundle.Bundle"],"world_regions":[]}', '{"definition_bundles":["/Game/NoWorld/Packages/Validation/Character/Bundle.Bundle"],"world_regions":[],"dependencies":[{"package_id":"kit:package.motion","minimum_version":1}]}')
    edit(root,contract,'rows in `package_dependencies`, not automatically installed by parsing the optional Pak manifest. Use `FOGPackageManagerService::SetDependency` after installing the dependencies, and use the exact approved edges. Registration and dependency changes deactivate affected records and dependents; register does not grant activation. Changed/deleted dependency edges need explicit supported canonical migration; no edge-deletion path is exposed in the package manager header. For this reason the independent update checker refuses changed edges unless a new validated migration is designed.', 'rows in `package_dependencies`. Native installation and retained revision selection parse and transactionally replace those minimum-version edges from authenticated manifest text. Exact version/hash pins remain authenticated in that manifest. Never use SetDependency to manufacture external edges from a plan. Registration does not grant activation; release consumers and deactivate/retire affected packages before replacement. The independent update checker deliberately holds edges fixed in its initial qualification scenarios, not as a general content restriction.')
    edit(root,contract,'Backup old artifact/receipt, keep authentic old installer decisions, and restore via native installation, not by manufacturing JSON.', 'Keep old artifacts/receipts and authentic installer decisions. Restore using the exact retained revision API; use authentic installation to repair missing or damaged bytes. Never manufacture JSON receipts.')
    edit(root,contract,'Native source validates declared map/bundle path collisions and direct assets; it **does not yet prove the whole Pak index or all transitive native references**.', 'Native source verifies the complete native Pak index for file and object-package collisions, and direct access/unload ownership uses that index. It does **not** yet prove all transitive hard, soft and dynamic native references or actor lifetime completeness.')
    edit(root,contract,'rejects multiple claimants (including installed inactive packages)', 'authenticates native declarations before rejecting multiple authenticated claimants (including installed inactive packages); a forged duplicate cannot displace valid content')
    android='docs/ANDROID_ACCEPTANCE.md'
    edit(root,android,'The runner invokes 18 exact existing source test names','The runner invokes 23 exact existing source test names')
    edit(root,android,'register explicit dependency edge, acquire dependency-first','transactionally register authenticated manifest edges, acquire dependency-first')
    edit(root,android,'Native safe withdrawal/unmount/deactivate','Native safe deactivation/withdrawal then inactive retirement')
    edit(root,android,'Missing/minimum version, cycle, base shadow','Missing/minimum version, exact revision/digest mismatch, cycle, base shadow')
    edit(root,android,'native reinstall exact trusted v1 artifact and manifest (not direct DB rewrite)','native exact retained revision restoration (not direct DB rewrite); authentic reacquisition only if bytes are missing/damaged')
    q=root/android; a=q.read_text(encoding='utf-8').splitlines()
    replacements={
      '- `Release` every consumer lease; `Unmount(package)`': '- Release every consumer lease, call the native host Deactivate on the affected package (withdrawal and logical deactivation are transactional), then RetireInactive in dependent-first order. If retirement fails, retain tracked residency and retry only when safe; do not replace bytes or advance simulation. Record exact old approval and edge versions. Do not mutate mounted files or infer version co-residency.',
      '- Call `Core.InstallVerifiedOptionalPackage`': '- Call Core.InstallVerifiedOptionalPackage with native authenticated expected ID/revision/SHA/manifest/mount order and absolute approved standalone Pak path. Its authenticated manifest owns all dependency declarations; install prerequisites and acquire through Core.ActivateInstalledDefinitionPackage or the actual consumer. Never inject plan edges into the DB. For map entry use existing World preparation, not arbitrary streaming from imported metadata.',
      '- If install/admission/load fails,': '- If install/admission/load fails, retain the previous canonical state or the explicit inactive verified candidate. Release, deactivate and retire as needed, then Core.RestoreVerifiedOptionalPackageRevision with the exact original trusted installer decision. Restore previous activation and verify actual resolved data. If a retained copy is missing/damaged, authenticate the exact bytes again through the installer. Preserve transitional receipts and old bytes until recovery is durable. If incompatible canonical changes occurred, use an explicit versioned migration/recovery; restore a prior save only with owner authorization and account for post-snapshot events. Storage relocation remains a separate native operation; test failure and retry.'}
    for key,value in replacements.items():
        matches=[i for i,line in enumerate(a) if line.startswith(key)]
        require(len(matches)==1,'Android guide anchor: '+key)
        a[matches[0]]=value
    q.write_text('\n'.join(a)+'\n',encoding='utf-8')
    (root/'docs/RECONCILIATION_20261209.md').write_text(CURRENT_CONTRACT,encoding='utf-8',newline='\n')
    (root/'evidence/current_source.json').write_text(json.dumps({'source_commit':SOURCE,'git_tree':TREE,
        'original_archive_sha256':ORIGINAL_SHA,'historical_commit':HISTORICAL,
        'native_verified':False,'android_verified':False},indent=2)+'\n',encoding='utf-8')
    subprocess.run([sys.executable,'-B',str(root/'scripts/generate_fixtures.py')],check=True,cwd=root)


CURRENT_CONTRACT = '''# Current content-only validation contract

Native source checkpoint: 7cccfc9104758ff912743d5ec568b2a387abea3a. Original archive retained unchanged; its old evidence is historical. The current checked fixture source pin is the native contract checkpoint, not evidence that an APK was compiled from it.

## Binding lifecycle and manifests

- Native JSON now includes `dependencies` beside `definition_bundles` and `world_regions`. Every dependency has `package_id` and `minimum_version`; optional `exact_version` must be at least that minimum and optional `exact_content_hash` is `sha256:<64 hex digits>` for a native external artifact. Receipt-authenticated JSON is authoritative. The plan mirrors it for audit only. An absent dependency declaration means no dependencies. Do not call `SetDependency` to manufacture external edges. Native trusted installation/reselection transactionally registers the declaration and replaces obsolete edges. An exact native receipt is required for every external artifact in the admitted closure.
- The complete actual indexed Pak files and object-package identities are verified before mount, including hidden/unadvertised collisions. Direct native asset access and loaded-object unload protection use the verified object index. The kit's `/Game` portable inventory and source Asset Registry graph are deliberately narrower qualification inputs: they are not proof of cooked hard/soft/dynamic imports, full native actor/consumer lifetimes or engine compatibility. Retain the source graph exporter and native audit requirements; never bypass those checks.
- To replace or withdraw content, checkpoint state, release all consumers and call the native host's dependency-aware `Deactivate`, then `RetireInactive` (dependent-first, retry only after references/streaming are released). GameCore's install and retained revision selection call retirement too. `Unmount` alone is not logical deactivation. Failed withdrawal/transaction must restore logical/registry state; failed physical retirement must retain exact residency until safe. Do not directly alter an imported world DB to grant trust or remove residency.
- Install through `Core.InstallVerifiedOptionalPackage`, activate through the host/appropriate runtime consumer; use `Core.RestoreVerifiedOptionalPackageRevision` for an exact retained rollback. Exact source bytes may be supplied again through the native trusted installer to repair a missing/damaged copy. Transitional receipts preserve the old authorized URI and new verified candidate until registration is durable. Relocation uses the same native verified storage authority; do not move or overwrite a mounted file. Power-loss recovery and every actual UE/Android operation still require native evidence.
- World streaming considers authenticated package declarations before counting competing claims. It still requires a genuine canonical location, actual bytes, package closure and resident level. Map publication alone does not grant a location, territorial claim, simulation or ownership. Existing `/Engine/Maps/Entry` carrier does not create an authored World. Package ecology and character visual resolution remain the current native registry-based contracts; read their actual source before authoring real assets.
- The real-Pak harness is now based on native declared edges, retirement and retained revision restoration. It remains optional development/test source and must be compiled once in an explicitly authorized disposable test project. The original source-graph and real-artifact build/cook procedures still apply; use actual compatible native assets and a true release baseline. A synthetic descriptor is not a native gameplay kit.

## Evidence and scope

The updated runner plans 23 existing source tests; report success only from an actual matching test-capable build. Offline fixtures and SQLite model remain synthetic. No real Pak, application build, mobile operation, Asterion training, author authentication, runtime competence, physical streaming or source-wide closure is implied. Old evidence files describe the original archive; current execution evidence is written separately. The preflight tests intentionally hold unrelated package revisions and dependency edges fixed for independent-update comparisons; real compatible authored changes and migrations are not prohibited. No new gameplay limit is introduced.

Asterion's verified original Checkpoint 19 SHA256 remains 42c47ae74ee097d78acc11ea1df98fc6637c768477fa0d8eccc6cf2e06e742b8. Its approved derivatives remain K01-K07 and E01-E09, not NoWorld's gameplay content types. Ordinary gameplay must not depend on an external authoring process. The provenance sidecars do not establish native Asterion semantics or operational competence.
'''


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('original_archive',type=Path)
    ap.add_argument('output',type=Path)
    a=ap.parse_args()
    archive=a.original_archive.resolve(strict=True); output=a.output.resolve()
    require(not output.exists(),'Output must not exist')
    output.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='noworld-kit-',dir=output.parent) as temp:
        root=Path(temp)/ARCHIVE_ROOT;root.mkdir()
        extract(archive,root);reconcile(root)
        tests=subprocess.run([sys.executable,'-B','-m','unittest','discover','-s','tests','-v'],cwd=root,text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
        (root/'evidence/current_local_tests.log').write_text(tests.stdout,encoding='utf-8',newline='\n')
        print(tests.stdout,end='');require(tests.returncode==0,'Reconciled offline tests failed')
        plans=[]
        for name in ('baseline','character_only','territory_only','both_v1','character_v2','territory_v2','both_v2'):
            result=subprocess.run([sys.executable,'-B','scripts/validate.py','fixtures/'+name+'.json'],cwd=root,text=True,capture_output=True,check=True)
            plans.append(json.loads(result.stdout))
        (root/'evidence/current_preflight.json').write_text(json.dumps(plans,indent=2)+'\n',encoding='utf-8')
        for name,pid in (('character_v2','kit:package.orion'),('territory_v2','kit:package.terrace')):
            result=subprocess.run([sys.executable,'-B','scripts/compare_revisions.py','fixtures/both_v1.json','fixtures/'+name+'.json',pid],cwd=root,text=True,capture_output=True,check=True)
            (root/('evidence/current_'+name+'_comparison.json')).write_text(result.stdout,encoding='utf-8')
        report=subprocess.run([sys.executable,'-B','scripts/native_tests.py','--editor','UEEditor-Cmd','--project','OfflineGame.uproject','--output','NativeReports'],cwd=root,text=True,capture_output=True,check=True)
        (root/'evidence/current_native_dry_run.json').write_text(report.stdout,encoding='utf-8')
        (root/'SHA256SUMS.txt').write_text(''.join(digest(p)+'  '+p.relative_to(root).as_posix()+'\n' for p in sorted(root.rglob('*')) if p.is_file() and p.name!='SHA256SUMS.txt'),encoding='utf-8')
        root.rename(output)
    print('Reconciled offline kit:',output)
    print('No Unreal or Android execution was performed.')


if __name__=='__main__':
    main()
