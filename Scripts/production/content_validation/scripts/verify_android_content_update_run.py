#!/usr/bin/env python3
"""Verify captured real signed Android package-update evidence without device access.

A consistency pass is not attestation of capture provenance, a game build, physical
acceptance, or proof that a particular player save was exercised.
"""
import argparse
import hashlib
import json
import re
import sqlite3
import subprocess
import sys
import zipfile
from contextlib import closing
from pathlib import Path

from authenticated_delivery import SCHEMA, UPDATE_SCHEMA, validate_payload, verify_envelope, write_new
from save_check import PACKAGE_TABLES, compare, conn_ro, snapshot
from validate import cid, decode_json, digest, integer, manifest, obj, package_dependencies, require, safe_file, sha

TEST_NAME = 'OfflineGame.Kit.RealPak.IndependentRevisions'
ROLES = ('shared','character_v1','character_v2','territory_v1','territory_v2')
PHASES = {'character-update':('character_v1','character_v2'),
          'territory-update':('territory_v1','territory_v2'),
          'character-rollback':('character_v2','character_v1'),
          'territory-rollback':('territory_v2','territory_v1')}


def exact_bytes(root, relative, expected):
    path = safe_file(root, relative)
    raw = path.read_bytes()
    require(sha(expected) and hashlib.sha256(raw).hexdigest()==expected,
            'captured byte hash mismatch: '+relative)
    return raw


def verify_scenario(path, approved_key, openssl):
    path = Path(path).resolve(strict=True)
    raw = path.read_bytes()
    scenario = obj(decode_json(raw), 'signed scenario')
    require(type(scenario.get('scenario_version')) is int and scenario['scenario_version']==3,
            'authenticated scenario version 3 required')
    require(all(sha(scenario.get(k)) for k in ('base_apk_sha256','base_registry_sha256')),
            'missing base artifact binding')
    require(all(isinstance(scenario.get(k),str) and re.fullmatch(r'[0-9a-f]{40}',scenario[k])
                for k in ('source_commit','source_tree')), 'missing exact source identity')
    require(cid(scenario.get('identity_id')) and cid(scenario.get('version_id')),
            'invalid character identity')
    rows = {}
    locations = {}
    for role in ROLES:
        row = obj(scenario[role], role)
        require(cid(row.get('package_id')) and integer(row.get('version')) and
                integer(row.get('mount_order'),0,100) and sha(row.get('sha256')),
                'invalid staged package row: '+role)
        pak = safe_file(path.parent,row['pak'])
        require(digest(pak)==row['sha256'], 'staged Pak digest mismatch: '+role)
        manifest_raw = exact_bytes(path.parent,row['manifest_file'],row['manifest_sha256'])
        manifest_text = manifest_raw.decode('utf-8')
        document = decode_json(manifest_raw)
        _, locations[role] = manifest(document)
        deps = package_dependencies(document.get('dependencies',[]),row['package_id'])
        require(deps==package_dependencies(row['dependencies'],row['package_id']),
                'staged dependency declarations differ from signed manifest: '+role)
        envelope = exact_bytes(path.parent,row['delivery'],row['delivery_sha256'])
        payload = validate_payload(verify_envelope(envelope,approved_key,openssl))
        expected = dict(package_id=row['package_id'],version=row['version'],pak_sha256=row['sha256'],
                        mount_order=row['mount_order'],manifest_json=manifest_text,
                        base_apk_sha256=scenario['base_apk_sha256'],
                        base_registry_sha256=scenario['base_registry_sha256'])
        require(all(payload[k]==v for k,v in expected.items()),'signed delivery differs from scenario: '+role)
        if role in ('character_v2','territory_v2'):
            prior=rows[role.replace('_v2','_v1')]
            require(payload['schema']==UPDATE_SCHEMA and payload['previous_revision']==dict(
                version=prior['version'],pak_sha256=prior['sha256'],manifest_sha256=prior['manifest_sha256']),
                'signed update does not bind the exact scenario baseline: '+role)
        else:
            require(payload['schema']==SCHEMA,'initial scenario package is not an initial delivery: '+role)
        rows[role] = dict(row,manifest_json=manifest_text,dependencies=deps)
    for first,second in (('character_v1','character_v2'),('territory_v1','territory_v2')):
        a,b = rows[first],rows[second]
        require(a['package_id']==b['package_id'] and a['version']<b['version'] and
                a['sha256']!=b['sha256'] and a['dependencies']==b['dependencies'],
                'invalid independent revision pair')
    shared = rows['shared']['package_id']
    require(len({shared,rows['character_v1']['package_id'],rows['territory_v1']['package_id']})==3 and
            len(rows['character_v1']['dependencies'])==1 and
            rows['character_v1']['dependencies'][0]['package_id']==shared and
            rows['character_v1']['dependencies'][0]['minimum_version']<=rows['shared']['version'] and
            not rows['territory_v1']['dependencies'] and not rows['shared']['dependencies'],
            'scenario dependency graph is not independent')
    for role,key in (('territory_v1','map_v1'),('territory_v2','map_v2')):
        require(len(locations[role])==1 and scenario[key] in locations[role].values(),
                'scenario map differs from signed manifest')
    require(set(locations['territory_v1'])==set(locations['territory_v2']),
            'territory revisions do not preserve canonical location identity')
    return scenario, rows, hashlib.sha256(raw).hexdigest()


def no_sidecars(path):
    require(not any(Path(str(path)+suffix).exists() for suffix in ('-wal','-shm','-journal')),
            'database must be a closed standalone snapshot: '+str(path))


def package_rows(path):
    no_sidecars(path)
    with closing(conn_ro(path)) as c:
        c.execute('BEGIN')
        c.row_factory=sqlite3.Row
        rows=[dict(row) for row in c.execute('SELECT * FROM content_packages')]
        packages={row['package_id']:row for row in rows}
        require(len(packages)==len(rows),'duplicate package identity in snapshot')
        edges=sorted(tuple(row) for row in c.execute(
            'SELECT package_id, dependency_package_id, minimum_version FROM package_dependencies'))
        return packages,edges


def check_package(row, expected, *, inactive=False):
    require(row is not None, 'expected canonical package missing: '+expected['package_id'])
    fields=dict(version=expected['version'],content_hash='sha256:'+expected['sha256'],
                installed=1,validated=1,manifest_json=expected['manifest_json'])
    if inactive:
        fields['activated']=0
    require(all(row.get(k)==v for k,v in fields.items()),
            'package metadata does not match exact expected revision: '+expected['package_id'])


def compare_phase(before,after,old,new,unchanged):
    no_sidecars(before); no_sidecars(after)
    diffs=compare(snapshot(before),snapshot(after),PACKAGE_TABLES)
    require(not diffs, 'saved logical data/schema changed: '+', '.join(diffs))
    a,ae=package_rows(before); b,be=package_rows(after)
    target=old['package_id']
    require(target==new['package_id'], 'phase target identity changed')
    check_package(a.get(target),old,inactive=True)
    check_package(b.get(target),new,inactive=True)
    require({k:v for k,v in a.items() if k!=target}=={k:v for k,v in b.items() if k!=target},
            'unrelated canonical package record changed')
    require(ae==be,'canonical package dependency edges changed')
    for row in unchanged:
        check_package(a.get(row['package_id']),row)
        check_package(b.get(row['package_id']),row)
    expected_edges=sorted((row['package_id'],d['package_id'],d['minimum_version'])
                          for row in (old,*unchanged) for d in row['dependencies'])
    relevant={row['package_id'] for row in (old,*unchanged)}
    require([e for e in ae if e[0] in relevant]==expected_edges,
            'canonical dependency edges do not match signed graph')
    return {'status':'LOGICAL_PRESERVATION_PASS','package_id':target,
            'from_revision':old['version'],'to_revision':new['version'],
            'unchanged_packages':sorted(row['package_id'] for row in unchanged),
            'checked_nonpackage_tables':len(set(snapshot(before)['tables'])-PACKAGE_TABLES)}


def verify_report(path):
    raw=Path(path).read_bytes()
    document=obj(decode_json(raw.removeprefix(b'\xef\xbb\xbf')),'automation report')
    rows=document.get('tests')
    require(isinstance(rows,list) and rows,'automation report has no tests')
    seen={}
    for row in rows:
        obj(row,'automation row')
        name=row.get('fullTestPath',row.get('testDisplayName'))
        require(isinstance(name,str) and name and name not in seen,'unnamed or duplicate automation row')
        seen[name]=row.get('state')
    require(seen.get(TEST_NAME)=='Success','real-Pak native test not reported as Success')
    require(all(state=='Success' for state in seen.values()),'automation report contains unsuccessful tests')
    return hashlib.sha256(raw).hexdigest()


def apk_identity(path, expected, apksigner):
    path=Path(path).resolve(strict=True)
    require(digest(path)==expected,'captured APK bytes differ from scenario')
    with zipfile.ZipFile(path) as apk:
        libraries={}
        for entry in apk.infolist():
            if not entry.filename.startswith('lib/arm64-v8a/') or not entry.filename.endswith('.so'):
                continue
            require(re.fullmatch(r'lib/arm64-v8a/[A-Za-z0-9_.+-]+\.so',entry.filename) and
                    entry.filename.casefold() not in libraries and not entry.is_dir() and entry.file_size>0,
                    'invalid/duplicate ARM64 library entry')
            h=hashlib.sha256()
            with apk.open(entry) as f:
                for block in iter(lambda:f.read(1024*1024),b''):
                    h.update(block)
            libraries[entry.filename.casefold()]=h.hexdigest()
        require('lib/arm64-v8a/libunreal.so' in libraries,'actual ARM64 Unreal game library missing')
    proc=subprocess.run([apksigner,'verify','--print-certs',str(path)],capture_output=True,text=True,check=False)
    require(proc.returncode==0,'APK signature verification failed')
    certs=sorted(re.findall(r'^Signer #\d+ certificate SHA-256 digest:\s*([0-9a-fA-F]{64})\s*$',
                            proc.stdout,re.MULTILINE))
    require(certs,'APK signature verifier did not report signer SHA-256')
    require(digest(path)==expected,'captured APK changed during verification')
    return {'sha256':expected,'certificate_sha256':[x.lower() for x in certs],
            'arm64_library_sha256':libraries,
            'asterion_native_library_present':'lib/arm64-v8a/libasterion_store.so' in libraries}


def verify_run(scenario_path,run_dir,apk_before,apk_after,report,approved_key,
               openssl='openssl',apksigner='apksigner'):
    require(sha(approved_key),'independently approved Ed25519 public key required')
    scenario,rows,scenario_hash=verify_scenario(scenario_path,approved_key,openssl)
    receipt_path=safe_file(run_dir,'signed-native-run.json')
    receipt_raw=receipt_path.read_bytes()
    receipt=obj(decode_json(receipt_raw.removeprefix(b'\xef\xbb\xbf')),'native run receipt')
    base=scenario['base_apk_sha256']
    require(receipt.get('schema')=='noworld.signed-real-pak-native-run.v1' and
            receipt.get('status')=='NATIVE_REAL_PAK_SIGNED_SCENARIO_PASS' and
            receipt.get('scenario_sha256')==scenario_hash and
            receipt.get('apk_before_sha256')==base and receipt.get('apk_after_sha256')==base,
            'native run receipt is not bound to the exact scenario and APK')
    apk=apk_identity(apk_before,base,apksigner)
    require(digest(apk_after)==base,'post-run APK differs from the verified signed APK')
    report_hash=verify_report(report)
    hashes=obj(receipt.get('snapshot_sha256'),'snapshot hashes')
    names={f'{phase}-{side}' for phase in PHASES for side in ('before','after')}
    require(set(hashes)==names and all(sha(x) for x in hashes.values()),'incomplete native snapshot custody')
    paths={name:safe_file(run_dir,name+'.db') for name in names}
    for name,path in paths.items():
        no_sidecars(path)
        require(digest(path)==hashes[name],'database snapshot digest mismatch: '+name)
    unchanged={'character-update':('shared','territory_v1'),
               'territory-update':('shared','character_v2'),
               'character-rollback':('shared','territory_v2'),
               'territory-rollback':('shared','character_v1')}
    results={}
    for phase,(old,new) in PHASES.items():
        results[phase]=compare_phase(paths[phase+'-before'],paths[phase+'-after'],
                                    rows[old],rows[new],[rows[x] for x in unchanged[phase]])
    for name,path in paths.items():
        no_sidecars(path)
        require(digest(path)==hashes[name],'snapshot changed during verification: '+name)
    require(digest(apk_after)==base and digest(receipt_path)==hashlib.sha256(receipt_raw).hexdigest() and
            digest(report)==report_hash and digest(scenario_path)==scenario_hash,'capture changed during verification')
    return {'status':'CAPTURED_SIGNED_SAME_APK_EVIDENCE_CONSISTENCY_PASS',
            'physical_acceptance_verified':False,'native_game_execution_independently_attested':False,
            'source_commit':scenario['source_commit'],'source_tree':scenario['source_tree'],
            'scenario_sha256':scenario_hash,'receipt_sha256':hashlib.sha256(receipt_raw).hexdigest(),
            'native_automation_report_sha256':report_hash,'apk':apk,'phases':results,
            'scope':'Captured disposable database and package transition consistency only; not device or gameplay acceptance.'}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('scenario','run-dir','apk-before','apk-after','report'):
        p.add_argument('--'+name,required=True,type=Path)
    p.add_argument('--approved-public-key',required=True)
    p.add_argument('--openssl',default='openssl')
    p.add_argument('--apksigner',default='apksigner')
    p.add_argument('--output',type=Path)
    a=p.parse_args()
    try:
        result=verify_run(a.scenario,a.run_dir,a.apk_before,a.apk_after,a.report,
                          a.approved_public_key,a.openssl,a.apksigner)
        raw=(json.dumps(result,indent=2)+'\n').encode('utf-8')
        if a.output: write_new(a.output,raw)
        print(raw.decode('utf-8'),end='')
        return 0
    except (OSError,ValueError,TypeError,KeyError,AttributeError,sqlite3.Error,zipfile.BadZipFile) as e:
        print(json.dumps({'status':'REJECTED','error':str(e)}),file=sys.stderr)
        return 2

if __name__=='__main__': raise SystemExit(main())
