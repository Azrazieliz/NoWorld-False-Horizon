#!/usr/bin/env python3
"""Compare independent update plans; preserve exact baseline and unaffected package revisions."""
import argparse,json,sys
from pathlib import Path
from validate import (validate_plan,read_pinned_json,require,manifest,safe_file,package_dependencies,
                      dependency_transition,validate_dependency_transition)

def compare_plans(before,after,changed,mode='fixture', *, return_plans=False):
    before,after=Path(before).resolve(),Path(after).resolve()
    _,a=validate_plan(before,mode,return_plan=True)
    _,b=validate_plan(after,mode,return_plan=True)
    require(a['release']==b['release'],'base release changed')
    p={x['package_id']:x for x in a['packages']};q={x['package_id']:x for x in b['packages']};require(changed in q,'target revision absent')
    require(set(p)-{changed}==set(q)-{changed},'unrelated package set changed')
    require(all(p[id]==q[id] for id in set(p)-{changed}),'unrelated package descriptor changed')
    if changed in p:
        x,y=p[changed],q[changed];require(y['version']>x['version'],'update must increase package revision (rollback separate)');require(x['sha256']!=y['sha256'],'revision changed without artifact change')
        old_manifest=read_pinned_json(safe_file(before.parent,x['manifest']),x['manifest_sha256'],'manifest byte hash mismatch')
        new_manifest=read_pinned_json(safe_file(after.parent,y['manifest']),y['manifest_sha256'],'manifest byte hash mismatch')
        _,loc_a=manifest(old_manifest);_,loc_b=manifest(new_manifest)
        release_key='director_first_release_content_id'
        require(release_key not in old_manifest or old_manifest[release_key]==new_manifest.get(release_key),
                'existing Director first-release binding changed; explicit release-authority migration required')
        require(set(loc_a)<=set(loc_b),'existing canonical location ID removed; explicit state migration required')
        def definitions(root,item):
            d=read_pinned_json(safe_file(root,item['definitions']),item['definitions_sha256'],'definition descriptor hash mismatch')
            return {(row['system'],row['id']):row.get('fields',{}) for bundle in d['bundles'] for row in bundle['assets']}
        old,new=definitions(before.parent,x),definitions(after.parent,y)
        require(old.keys()<=new.keys(),'existing definition ID removed; explicit state migration required')
        for (system,ident),fields in old.items():
            replacement=new[system,ident]
            if system=='character_visual':
                fields,replacement=fields['entries'][0],replacement['entries'][0]
            elif system!='appearance':
                continue
            require(fields.get('identity_id')==replacement.get('identity_id'),
                    f'existing Version rebound to a different canonical identity for {ident}; explicit migration required')
            key=fields.get('wardrobe_state_json_field')
            require(not key or replacement.get('wardrobe_state_json_field')==key,
                    f'existing wardrobe state selector changed for {ident}; explicit state migration required')
            if key:
                if system=='appearance':
                    old_choices=[row['wardrobe_id'] for row in fields['wardrobes']]
                    new_choices=[row['wardrobe_id'] for row in replacement['wardrobes']]
                else:
                    old_choices=fields.get('approved_wardrobe_choices',[])
                    new_choices=replacement.get('approved_wardrobe_choices',[])
                require({value.casefold() for value in old_choices}<={value.casefold() for value in new_choices},
                        f'existing wardrobe choice removed for {ident}; explicit state migration required')
        transition=validate_dependency_transition(new_manifest,changed,y['version'])
        if package_dependencies(x['dependencies'],changed)!=package_dependencies(y['dependencies'],changed):
            require(mode=='artifact' and transition is not None and
                    transition==dependency_transition(p,changed,y['version'],y['dependencies']),
                    'dependency edges changed without the exact reviewed predecessor and provider set')
        else:
            require(transition is None and x['dependencies']==y['dependencies'],
                    'unchanged edges cannot carry a migration or unreviewed declaration changes')
    result={'status':'INDEPENDENT_UPDATE_PLAN_PASS','changed_package':changed,'operation':'update' if changed in p else 'addition','untouched_packages':sorted(set(q)-{changed}),'base_apk_sha256':b['release']['apk_sha256'],'native_verified':False}
    return (result,a,b) if return_plans else result

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('before');p.add_argument('after');p.add_argument('package_id');p.add_argument('--mode',choices=['fixture','artifact'],default='fixture');args=p.parse_args()
    try:print(json.dumps(compare_plans(args.before,args.after,args.package_id,args.mode),indent=2));return 0
    except (OSError,ValueError,TypeError,KeyError) as e: print(json.dumps({'status':'REJECTED','error':str(e)}),file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
