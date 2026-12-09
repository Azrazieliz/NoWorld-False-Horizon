#!/usr/bin/env python3
"""Compare independent update plans; preserve exact baseline and unaffected package revisions."""
import argparse,json,sys
from pathlib import Path
from validate import validate_plan,read_json,require,manifest,safe_file

def compare_plans(before,after,changed,mode='fixture'):
    before,after=Path(before).resolve(),Path(after).resolve();validate_plan(before,mode);validate_plan(after,mode)
    a,b=read_json(before),read_json(after); require(a['release']==b['release'],'base release changed')
    p={x['package_id']:x for x in a['packages']};q={x['package_id']:x for x in b['packages']};require(changed in q,'target revision absent')
    require(set(p)-{changed}==set(q)-{changed},'unrelated package set changed')
    require(all(p[id]==q[id] for id in set(p)-{changed}),'unrelated package descriptor changed')
    if changed in p:
        x,y=p[changed],q[changed];require(y['version']>x['version'],'update must increase package revision (rollback separate)');require(x['sha256']!=y['sha256'],'revision changed without artifact change')
        _,loc_a=manifest(read_json(safe_file(before.parent,x['manifest'])));_,loc_b=manifest(read_json(safe_file(after.parent,y['manifest'])))
        require(set(loc_a)<=set(loc_b),'existing canonical location ID removed; explicit state migration required')
        def keys(root,item):
            d=read_json(safe_file(root,item['definitions']));return {(row['system'],row['id']) for bundle in d['bundles'] for row in bundle['assets']}
        require(keys(before.parent,x)<=keys(after.parent,y),'existing definition ID removed; explicit state migration required')
        require(x['dependencies']==y['dependencies'],'dependency edges changed; explicit native edge migration required')
    return {'status':'INDEPENDENT_UPDATE_PLAN_PASS','changed_package':changed,'operation':'update' if changed in p else 'addition','untouched_packages':sorted(set(q)-{changed}),'base_apk_sha256':b['release']['apk_sha256'],'native_verified':False}

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('before');p.add_argument('after');p.add_argument('package_id');p.add_argument('--mode',choices=['fixture','artifact'],default='fixture');args=p.parse_args()
    try:print(json.dumps(compare_plans(args.before,args.after,args.package_id,args.mode),indent=2));return 0
    except (OSError,ValueError,TypeError,KeyError) as e: print(json.dumps({'status':'REJECTED','error':str(e)}),file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
