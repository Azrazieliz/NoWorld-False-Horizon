#!/usr/bin/env python3
"""Inventory only the explicit package root in an isolated cooked Content tree."""
import argparse,json,sys
from pathlib import Path
from validate import PREFIX,EXT,inventory,require
from cooked_registry_contract import REGISTRY_SUFFIX

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--cooked-content',required=True);p.add_argument('--root',required=True,help='Exact /Game/NoWorld/Packages/... root');p.add_argument('--output',required=True);a=p.parse_args()
    try:
        require(a.root.startswith(PREFIX) and all(x not in ('','.','..') for x in a.root.removeprefix('/Game/').split('/')) and '\\' not in a.root,'invalid optional root')
        content=Path(a.cooked_content).resolve(strict=True);directory=content/a.root.removeprefix('/Game/');require(directory.is_dir() and directory.resolve().is_relative_to(content),'missing cooked root')
        files=[]
        for path in directory.rglob('*'):
            require(not path.is_symlink(),'symlink in cooked root')
            if path.is_file():
                require(path.suffix in EXT or path.name.endswith(REGISTRY_SUFFIX),f'unsupported cooked file requires manual native audit: {path}');files.append('/Game/'+path.relative_to(content).as_posix())
        require(files,'empty cooked root');files.sort();inventory(files)
        with Path(a.output).open('x',encoding='utf-8') as f:json.dump(files,f,indent=2);f.write('\n')
        print(f'{len(files)} cooked file entries; verify full cross-root dependency closure separately.');return 0
    except (OSError,ValueError) as e:print(str(e),file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
