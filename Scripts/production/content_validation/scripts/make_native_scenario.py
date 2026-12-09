#!/usr/bin/env python3
"""Prepare native-test inputs from verified real-artifact plans; never install content."""
import argparse,json,sys,shutil
from pathlib import Path
from validate import validate_plan,read_json,safe_file,require,manifest,cid
from compare_revisions import compare_plans

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--v1',required=True);p.add_argument('--character-v2',required=True);p.add_argument('--territory-v2',required=True);p.add_argument('--character-package',required=True);p.add_argument('--territory-package',required=True);p.add_argument('--identity-id',required=True);p.add_argument('--version-id',required=True);p.add_argument('--output',required=True,help='New portable staging directory; no device access');a=p.parse_args()
    try:
        v1,c2,t2=[Path(x).resolve() for x in (a.v1,a.character_v2,a.territory_v2)];compare_plans(v1,c2,a.character_package,'artifact');compare_plans(v1,t2,a.territory_package,'artifact');require(cid(a.identity_id) and cid(a.version_id),'invalid exact character IDs')
        def rows(path):return {r['package_id']:r for r in read_json(path)['packages']}
        dest=Path(a.output).resolve();require(not dest.exists(),'staging output must be new')
        staged=[]
        def wire(path,r):
            # Keep source assets untouched. Native test resolves files relative to scenario.
            folder=f'packages/{len(staged)+1:02d}-v{r["version"]}'
            pak=folder+'/content.pak';mf=folder+'/manifest.json';staged.extend([(safe_file(path.parent,r['artifact']),pak),(safe_file(path.parent,r['manifest']),mf)])
            return {k:r[k] for k in ('package_id','version','sha256','mount_order','dependencies')}|{'pak':pak,'manifest_file':mf}
        r1=rows(v1);rc=rows(c2);rt=rows(t2);shared=[r for k,r in r1.items() if k not in (a.character_package,a.territory_package)];require(len(shared)==1,'native test scenario requires one shared optional dependency; use separate runs for larger closure')
        require(len(r1[a.character_package]['dependencies'])==1 and r1[a.character_package]['dependencies'][0]['package_id']==shared[0]['package_id'],'fixture character must depend on the exact shared package');require(not r1[a.territory_package]['dependencies'] and not shared[0]['dependencies'],'scenario requires an independent territory and shared root')
        def map_path(path,r):
            _,regions=manifest(read_json(safe_file(path.parent,r['manifest'])));require(len(regions)==1,'scenario requires one mapped territory location');return next(iter(regions.values()))
        result={'scenario_version':1,'identity_id':a.identity_id,'version_id':a.version_id,'map_v1':map_path(v1,r1[a.territory_package]),'map_v2':map_path(t2,rt[a.territory_package]),'shared':wire(v1,shared[0]),'character_v1':wire(v1,r1[a.character_package]),'character_v2':wire(c2,rc[a.character_package]),'territory_v1':wire(v1,r1[a.territory_package]),'territory_v2':wire(t2,rt[a.territory_package])}
        dest.mkdir(parents=True,exist_ok=False)
        for source,relative in staged:
            target=dest/relative;target.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(source,target)
            from validate import digest
            require(digest(source)==digest(target),'staging copy hash mismatch')
        with (dest/'scenario.json').open('x',encoding='utf-8') as f:json.dump(result,f,indent=2);f.write('\n')
        print('Native test scenario written; no installation performed.');return 0
    except (OSError,ValueError,TypeError,KeyError) as e:print(str(e),file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
