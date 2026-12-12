#!/usr/bin/env python3
"""Hash already-authored real inputs into a NEW plan. Does not authenticate or install them."""
import argparse,json,os,sys,tempfile
from pathlib import Path
from validate import read_json,safe_file,digest,require,validate_plan

def publish_new_json(value, destination, validate=None):
    """Publish a complete new JSON file without replacing a concurrent writer."""
    candidate=None
    try:
        # Keep relative evidence paths identical during offline validation.
        with tempfile.NamedTemporaryFile(mode='w',encoding='utf-8',dir=destination.parent,
                prefix='.'+destination.name+'.',suffix='.validating',delete=False) as stream:
            candidate=Path(stream.name)
            json.dump(value,stream,indent=2)
            stream.write('\n')
            stream.flush()
            os.fsync(stream.fileno())
        result = validate(candidate) if validate else None
        if os.name=='nt':
            # Windows rename fails if destination exists.
            candidate.rename(destination)
        else:
            # POSIX rename would overwrite; a sibling hard link commits only
            # if no earlier/concurrent writer owns the requested output.
            os.link(candidate,destination)
        return result
    finally:
        if candidate is not None:
            candidate.unlink(missing_ok=True)


def publish_validated_plan(plan, destination):
    """Make the public path a validated commit marker, never a partial file."""
    return publish_new_json(plan, destination, lambda candidate: validate_plan(candidate, 'artifact'))


def seal_plan(plan, root):
    release = plan['release']
    require(release.get('fixture') is False, 'real artifact plan required')
    for field in ('apk', 'engine_build_id_file', 'release_registry', 'base_inventory'):
        key = 'engine_build_id_sha256' if field == 'engine_build_id_file' else field + '_sha256'
        release[key] = digest(safe_file(root, release[field]))
    for item in plan['packages']:
        require(item.get('fixture') is False, 'synthetic package cannot be sealed as real')
        item['sha256'] = digest(safe_file(root, item['artifact']))
        for field in ('manifest', 'inventory', 'definitions', 'asset_graph', 'provenance',
                      'cooked_input_receipt', 'pak_verification'):
            item[field + '_sha256'] = digest(safe_file(root, item[field]))
        item['release_apk_sha256'] = release['apk_sha256']
        item['release_registry_sha256'] = release['release_registry_sha256']
        item['engine_build_id_sha256'] = release['engine_build_id_sha256']
    return plan


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('draft');p.add_argument('output');a=p.parse_args()
    try:
        src=Path(a.draft).resolve(); requested=Path(a.output)
        dst=requested.parent.resolve()/requested.name
        require(src.parent==dst.parent and not dst.exists() and not dst.is_symlink(),'output must be new and in same directory as draft')
        plan = seal_plan(read_json(src), src.parent)
        print(json.dumps(publish_validated_plan(plan, dst), indent=2));return 0
    except (OSError,ValueError,TypeError,KeyError) as e:print('REJECTED: '+str(e),file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
