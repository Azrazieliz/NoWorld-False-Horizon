#!/usr/bin/env python3
"""Hash already-authored real inputs into a NEW plan. Does not authenticate or install them."""
import argparse,json,sys
from pathlib import Path
from validate import read_json,safe_file,digest,require,validate_plan

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('draft');p.add_argument('output');a=p.parse_args()
    try:
        src=Path(a.draft).resolve();dst=Path(a.output).resolve();require(src.parent==dst.parent and not dst.exists(),'output must be new and in same directory as draft');r=read_json(src);rel=r['release'];require(rel.get('fixture') is False,'real artifact plan required')
        for field in ('apk','engine_build_id_file','release_registry','base_inventory'):
            key={'engine_build_id_file':'engine_build_id_sha256'}.get(field,field+'_sha256');rel[key]=digest(safe_file(src.parent,rel[field]))
        for item in r['packages']:
            require(item.get('fixture') is False,'synthetic package cannot be sealed as real');item['sha256']=digest(safe_file(src.parent,item['artifact']))
            for field in ('manifest','inventory','definitions','asset_graph','provenance','cooked_input_receipt'):item[field+'_sha256']=digest(safe_file(src.parent,item[field]))
            item['release_apk_sha256']=rel['apk_sha256'];item['release_registry_sha256']=rel['release_registry_sha256']
            item['engine_build_id_sha256']=rel['engine_build_id_sha256']
        with dst.open('x',encoding='utf-8') as f:json.dump(r,f,indent=2);f.write('\n')
        print(json.dumps(validate_plan(dst,'artifact'),indent=2));return 0
    except (OSError,ValueError,TypeError,KeyError) as e:print('REJECTED (if a new plan was written, retain only as failed evidence): '+str(e),file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
