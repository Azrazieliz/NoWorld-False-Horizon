#!/usr/bin/env python3
"""Read the specified local Git object database, not the working tree; no network or writes."""
import argparse,json,subprocess,sys
from pathlib import Path
from validate import PIN,require,read_json
ROOT=Path(__file__).resolve().parents[1]

def git(repo,*args):
    p=subprocess.run(['git','-C',str(repo),*args],capture_output=True,text=True)
    require(p.returncode==0,p.stderr.strip() or 'git failed');return p.stdout.strip()
def verify(repo):
    evidence=json.loads((ROOT/'evidence/source_provenance.json').read_text(encoding='utf-8'))
    require(git(repo,'rev-parse',PIN+'^{commit}')==PIN,'current pinned commit not present')
    require(git(repo,'rev-parse',PIN+'^{tree}')=='5fd12b00f789914f461e6e9de12a9ab6d8fbd4ee','current pinned tree differs')
    historical=evidence['commit']
    require(git(repo,'rev-parse',historical+'^{commit}')==historical,'historical kit source commit not present')
    errors=[]
    for path,sha in evidence['blobs'].items():
        actual=git(repo,'rev-parse',historical+':'+path)
        if actual!=sha:errors.append({'path':path,'expected':sha,'actual':actual})
    return {'status':'PINNED_GIT_OBJECTS_MATCH' if not errors else 'MISMATCH','commit':PIN,'historical_commit':historical,'historical_blob_count':len(evidence['blobs']),'mismatches':errors,'working_tree_verified':False}
def verify_artifact_source(repo,plan):
    release=read_json(plan)['release']
    require(release.get('fixture') is False and release.get('native_reference_contract') in
            ('cooked_registry_v1', 'cooked_registry_v2'),
            'actual release contract required')
    commit,tree=release['source_commit'],release['source_tree']
    import re
    require(all(isinstance(x,str) and re.fullmatch(r'[0-9a-f]{40}',x) for x in (commit,tree)),
            'invalid actual source identities')
    require(git(repo,'rev-parse',commit+'^{commit}')==commit,'actual source commit not present')
    require(git(repo,'rev-parse',commit+'^{tree}')==tree,'actual source tree differs')
    native=git(repo,'show',commit+':Source/OfflineGame/Private/Runtime/OGLocallyInstalledPackageProvider.cpp')
    require('ReadCookedNativeReferences' in native and 'BaseRegistrySha256' in native,
            'selected source does not contain the native reference contract')
    return {'status':'ACTUAL_SOURCE_OBJECTS_MATCH','commit':commit,'tree':tree,
            'working_tree_verified':False,'native_verified':False}
def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('repository',type=Path);p.add_argument('--artifact-plan',type=Path);args=p.parse_args()
    try:
        r=verify_artifact_source(args.repository,args.artifact_plan) if args.artifact_plan else verify(args.repository)
        print(json.dumps(r,indent=2));return 0 if not r.get('mismatches') else 2
    except (OSError,ValueError) as e:print(json.dumps({'status':'UNAVAILABLE','error':str(e)}),file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
