#!/usr/bin/env python3
"""Create and verify a local Pak from explicit cooked files, never run a cook/build/device command.
Dry-run by default; --execute-local requires the operator's separate approval.
"""
import argparse,hashlib,json,re,subprocess,sys,tempfile
from pathlib import Path
from validate import inventory,read_json,require,digest,Rejected,EXT

def prepare(cooked_content, inv, base_inv, output):
    root=Path(cooked_content).resolve(strict=True); out=Path(output).resolve()
    require(root.is_dir(),'cooked Content directory required')
    require(not out.exists(),'output directory already exists')
    require(not out.is_relative_to(root),'output must not be within cooked Content')
    mains=inventory(inv);base=inventory(base_inv,False);require(not set(mains)&set(base),'Pak collision with base release')
    require(not {p.casefold() for p in inv}&{p.casefold() for p in base_inv},'Pak indexed-file collision with base release')
    source=[];lines=[]
    for logical in sorted(inv):
        rel=logical.removeprefix('/Game/');p=root/rel
        require(p.is_file() and p.resolve().is_relative_to(root),'cooked input missing or escaped: '+str(p))
        for a in [p,*p.parents]:
            if a==root:break
            require(not a.is_symlink(),'symlink in cooked payload')
        require(p.stat().st_size>0,'empty cooked input'); require(not any(ch in str(p) for ch in ('"','\n','\r')),'unsafe response path')
        source.append({'file':logical,'size':p.stat().st_size,'sha256':digest(p)})
        lines.append('"'+str(p)+'" "../../../OfflineGame/Content/'+rel+'"')
    # Require all known sidecars from the cooked tree for selected main packages.
    for main in mains.values():
        stem=(root/main.removeprefix('/Game/')).with_suffix('')
        for extension in EXT|{'.m.ubulk'}:
            p=stem.with_suffix(extension)
            if p.exists():require('/Game/'+p.relative_to(root).as_posix() in inv,'missing companion file: '+str(p))
    return lines,source

def snapshot_inputs(root, source, directory):
    """Make the exact receipted cooked bytes the UnrealPak response inputs."""
    root=Path(root).resolve(strict=True)
    require(not directory.resolve().is_relative_to(root),'snapshot must be outside cooked Content')
    inventory([item['file'] for item in source])
    lines=[]
    for item in source:
        rel=item['file'].removeprefix('/Game/')
        original=root/rel
        require(original.is_file() and original.resolve().is_relative_to(root),'cooked input missing or escaped: '+str(original))
        for component in (original,*original.parents):
            if component==root:break
            require(not component.is_symlink(),'symlink in cooked payload')
        target=directory/rel
        require(not any(ch in str(target) for ch in ('"', '\n', '\r')),'unsafe response path')
        target.parent.mkdir(parents=True,exist_ok=True)
        hashed=hashlib.sha256()
        size=0
        with original.open('rb') as src,target.open('xb') as dst:
            for chunk in iter(lambda: src.read(1024*1024),b''):
                dst.write(chunk)
                hashed.update(chunk)
                size+=len(chunk)
        require(size==item['size'] and hashed.hexdigest()==item['sha256'],
                'cooked input changed before packaging: '+item['file'])
        lines.append('"'+str(target)+'" "../../../OfflineGame/Content/'+rel+'"')
    return lines


def parse_list(log):
    # UnrealPak logs may list relative filenames with a common mount point or full mounted paths.
    mounts=re.findall(r'Mount point\s*[:=]?\s*(.*?)\s*$',log,re.M|re.I)
    mount=mounts[-1].strip().strip('"').replace('\\','/') if mounts else ''
    paths=[]
    for line in log.splitlines():
        if not re.search(r'offset\s*:',line,re.I):continue
        m=re.search(r'"([^"\r\n]+)"\s+offset\s*:',line,re.I)
        require(m is not None,'unrecognized UnrealPak index line: '+line)
        path=m.group(1).replace('\\','/')
        if not path.startswith('../../../'):
            require(mount,'relative Pak index without mount point');path=mount.rstrip('/')+'/'+path.lstrip('/')
        prefix='../../../OfflineGame/Content/'
        require(path.startswith(prefix),'unexpected Pak mount or non-content file: '+path)
        paths.append('/Game/'+path[len(prefix):])
    require(paths,'no recognizable indexed entries; inspect actual UnrealPak output')
    inventory(paths);return sorted(paths)

def run_tool(tool,args,log):
    r=subprocess.run([str(tool),*args],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,encoding='utf-8',errors='replace')
    Path(log).write_text(r.stdout,encoding='utf-8');require(r.returncode==0,f'UnrealPak failed ({r.returncode}): {log}');return r.stdout

def verify_pak(tool,pak,inv,out,input_receipt_sha256):
    require(pak.is_file() and pak.suffix.lower()=='.pak','standalone Pak required')
    require(not any(pak.with_suffix(e).exists() for e in ('.utoc','.ucas')),'IoStore companion rejected')
    pre=digest(pak); listed=parse_list(run_tool(tool,[str(pak),'-List'],out/'pak_list.log'))
    require(listed==sorted(inv),'actual Pak index differs from declared inventory')
    run_tool(tool,[str(pak),'-Test'],out/'pak_test.log');require(digest(pak)==pre,'Pak changed during verification')
    report={'status':'UNREALPAK_LIST_AND_TEST_PASSED','sha256':pre,'files':inv,'cooked_input_receipt_sha256':input_receipt_sha256,'runtime_verified':False}
    (out/'pak_verification.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8');return report

def build_pak(cooked_content, inv, base_inv, out, unrealpak):
    out = Path(out).resolve()
    _, source = prepare(cooked_content, inv, base_inv, out)
    tool = Path(unrealpak).resolve(strict=True)
    require(tool.is_file(), 'UnrealPak missing')
    out.mkdir(parents=True, exist_ok=False)
    response = out / 'pak_response.txt'
    pak = out / 'content.pak'
    with tempfile.TemporaryDirectory(prefix='noworld_cooked_', dir=out.parent) as staged:
        staged = Path(staged)
        snapshot_lines = snapshot_inputs(cooked_content, source, staged)
        response.write_text('\n'.join(snapshot_lines) + '\n', encoding='utf-8')
        run_tool(tool, [str(pak), '-Create=' + str(response), '-compress', '-compressionformats=Zlib'],
                 out / 'pak_create.log')
        for item in source:
            path = staged / item['file'].removeprefix('/Game/')
            require(digest(path) == item['sha256'], 'verified cooked snapshot changed during packaging')
    for item in source:
        path = Path(cooked_content) / item['file'].removeprefix('/Game/')
        require(digest(path) == item['sha256'], 'cooked input changed during packing')
    receipt = out / 'cooked_input_receipt.json'
    receipt.write_text(json.dumps(source, indent=2) + '\n', encoding='utf-8')
    result = verify_pak(tool, pak, inv, out, digest(receipt))
    result['input_files'] = source
    return result

def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--cooked-content',required=True);ap.add_argument('--inventory',required=True);ap.add_argument('--base-inventory',required=True);ap.add_argument('--output',required=True);ap.add_argument('--unrealpak');ap.add_argument('--execute-local',action='store_true');args=ap.parse_args()
    try:
        inv=read_json(args.inventory);base=read_json(args.base_inventory);out=Path(args.output).resolve()
        if args.execute_local:
            require(args.unrealpak,'explicit matching UnrealPak executable required')
            result = build_pak(args.cooked_content, inv, base, out, args.unrealpak)
        else:
            lines, source = prepare(args.cooked_content, inv, base, out)
            result = {'status':'DRY_RUN_ONLY','input_files':source,'response_lines':lines,'runtime_verified':False}
        print(json.dumps(result,indent=2));return 0
    except (OSError,ValueError,TypeError,KeyError) as e:print(json.dumps({'status':'REJECTED','error':str(e)}),file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
