#!/usr/bin/env python3
"""Prepare native-test inputs from verified real-artifact plans; never install content."""
import argparse,json,sys,shutil
from pathlib import Path
from validate import read_pinned_json,safe_file,require,manifest,cid,digest,sha
from compare_revisions import compare_plans
from authenticated_delivery import prepare_payload, verify_envelope
import hashlib

def copy_pinned_input(source,target,expected):
    require(sha(expected),'staging requires an exact reviewed input hash')
    target.parent.mkdir(parents=True,exist_ok=True)
    shutil.copyfile(source,target)
    require(digest(target)==expected,'staged bytes differ from the reviewed input: '+str(source))


def require_character_target(root, row, identity_id, version_id):
    descriptor=read_pinned_json(safe_file(root,row['definitions']),row['definitions_sha256'],
        'definition descriptor hash mismatch')
    found=set()
    for bundle in descriptor['bundles']:
        for entry in bundle['assets']:
            if entry['id']!=version_id:
                continue
            fields=entry.get('fields',{})
            if entry['system']=='character_visual':
                fields=fields['entries'][0]
            elif entry['system']!='appearance':
                continue
            if (fields.get('identity_id'),fields.get('version_id'))==(identity_id,version_id):
                found.add(entry['system'])
    require(found=={'character_visual','appearance'},
            'reviewed package does not publish the exact character target')


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--v1',required=True);p.add_argument('--character-v2',required=True);p.add_argument('--territory-v2',required=True);p.add_argument('--character-package',required=True);p.add_argument('--territory-package',required=True);p.add_argument('--identity-id',required=True);p.add_argument('--version-id',required=True);p.add_argument('--output',required=True,help='New portable staging directory; no device access');p.add_argument('--delivery-dir',type=Path,help='Directory containing externally signed shared/character_v1/character_v2/territory_v1/territory_v2 JSON envelopes');p.add_argument('--approved-public-key');p.add_argument('--openssl',default='openssl');p.add_argument('--legacy-unsigned',action='store_true',help='Explicit historical trusted fixture only, NOT authenticated same-APK qualification');a=p.parse_args()
    try:
        require(a.legacy_unsigned != bool(a.delivery_dir),'choose signed deliveries or explicitly legacy unsigned')
        require(a.legacy_unsigned or sha(a.approved_public_key),'signed scenario requires independently approved Ed25519 public key')
        v1,c2,t2=[Path(x).resolve() for x in (a.v1,a.character_v2,a.territory_v2)]
        _,baseline,character_update=compare_plans(v1,c2,a.character_package,'artifact',return_plans=True)
        _,same_baseline,territory_update=compare_plans(v1,t2,a.territory_package,'artifact',return_plans=True)
        require(baseline==same_baseline,'baseline changed between independent verified comparisons')
        require(cid(a.identity_id) and cid(a.version_id),'invalid exact character IDs')
        def rows(plan):return {r['package_id']:r for r in plan['packages']}
        dest=Path(a.output).resolve();require(not dest.exists(),'staging output must be new')
        staged=[]
        def wire(path,r,role):
            # Keep source assets untouched. Native test resolves files relative to scenario.
            folder=f'packages/{len(staged)+1:02d}-v{r["version"]}'
            pak=folder+'/content.pak';mf=folder+'/manifest.json'
            staged.extend([(safe_file(path.parent,r['artifact']),pak,r['sha256']),
                           (safe_file(path.parent,r['manifest']),mf,r['manifest_sha256'])])
            row={k:r[k] for k in ('package_id','version','sha256','mount_order','dependencies','manifest_sha256')}|{'pak':pak,'manifest_file':mf}
            if not a.legacy_unsigned:
                envelope=safe_file(a.delivery_dir,role+'.json')
                raw=envelope.read_bytes()
                signed=verify_envelope(raw,a.approved_public_key,a.openssl)
                require(signed==prepare_payload(path,r['package_id'],baseline=v1 if role in ('character_v2','territory_v2') else None),'signed delivery differs from exact reviewed artifact plan: '+role)
                row['delivery']=folder+'/delivery.json'
                row['delivery_sha256']=hashlib.sha256(raw).hexdigest()
                staged.append((envelope,row['delivery'],row['delivery_sha256']))
            return row
        r1=rows(baseline);rc=rows(character_update);rt=rows(territory_update);shared=[r for k,r in r1.items() if k not in (a.character_package,a.territory_package)];require(len(shared)==1,'native test scenario requires one shared optional dependency; use separate runs for larger closure')
        require(len(r1[a.character_package]['dependencies'])==1 and r1[a.character_package]['dependencies'][0]['package_id']==shared[0]['package_id'],'fixture character must depend on the exact shared package');require(not r1[a.territory_package]['dependencies'] and not shared[0]['dependencies'],'scenario requires an independent territory and shared root')
        require_character_target(v1.parent,r1[a.character_package],a.identity_id,a.version_id)
        require_character_target(c2.parent,rc[a.character_package],a.identity_id,a.version_id)
        result={'scenario_version':2 if a.legacy_unsigned else 3,'identity_id':a.identity_id,'version_id':a.version_id,
                'shared':wire(v1,shared[0],'shared'),
                'character_v1':wire(v1,r1[a.character_package],'character_v1'),
                'character_v2':wire(c2,rc[a.character_package],'character_v2'),
                'territory_v1':wire(v1,r1[a.territory_package],'territory_v1'),
                'territory_v2':wire(t2,rt[a.territory_package],'territory_v2')}
        if not a.legacy_unsigned:
            result.update(base_apk_sha256=baseline['release']['apk_sha256'],
                          base_registry_sha256=baseline['release']['release_registry_sha256'],
                          source_commit=baseline['release']['source_commit'],source_tree=baseline['release']['source_tree'])
        dest.mkdir(parents=True,exist_ok=False)
        for source,relative,expected in staged:
            copy_pinned_input(source,dest/relative,expected)
        for revision in ('v1','v2'):
            row=result['territory_'+revision]
            _,regions=manifest(read_pinned_json(dest/row['manifest_file'],row['manifest_sha256'],
                'staged manifest byte hash mismatch'))
            require(len(regions)==1,'scenario requires one mapped territory location')
            result['map_'+revision]=next(iter(regions.values()))
        with (dest/'scenario.json').open('x',encoding='utf-8') as f:json.dump(result,f,indent=2);f.write('\n')
        print('Signed scenario staged; no installation performed.' if not a.legacy_unsigned else
              'Legacy unsigned diagnostic scenario staged; NOT authenticated same-APK qualification.');return 0
    except (OSError,ValueError,TypeError,KeyError) as e:print(str(e),file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
