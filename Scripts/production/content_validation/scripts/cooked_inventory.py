#!/usr/bin/env python3
"""Inventory only the explicit package root in an isolated cooked Content tree."""
import argparse,json,re,sys
from pathlib import Path
from validate import PREFIX,EXT,inventory,require
from cooked_registry_contract import REGISTRY_SUFFIX

def package_root(content, logical):
    require(isinstance(logical, str) and logical.startswith(PREFIX) and
            re.fullmatch(r'[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)*', logical.removeprefix(PREFIX)),
            'invalid optional root')
    directory = content / logical.removeprefix('/Game/')
    require(directory.is_dir() and directory.resolve().is_relative_to(content),
            'missing or escaped package root: ' + logical)
    for component in (directory, *directory.parents):
        if component == content:
            break
        require(not component.is_symlink(), 'symlink in package root: ' + str(component))
    return directory


def collect_inventory(cooked_content, roots):
    content = Path(cooked_content).resolve(strict=True)
    files = []
    for logical in roots:
        directory = package_root(content, logical)
        for path in directory.rglob('*'):
            require(not path.is_symlink(), 'symlink in cooked root')
            if path.is_file():
                require(path.suffix in EXT or path.name.endswith(REGISTRY_SUFFIX),
                        f'unsupported cooked file requires manual native audit: {path}')
                files.append('/Game/' + path.relative_to(content).as_posix())
    files.sort()
    require(inventory(files), 'no cooked object packages in selected roots')
    return files


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--cooked-content',required=True);p.add_argument('--root',required=True,help='Exact /Game/NoWorld/Packages/... root');p.add_argument('--output',required=True);a=p.parse_args()
    try:
        files = collect_inventory(a.cooked_content, [a.root])
        with Path(a.output).open('x',encoding='utf-8') as f:json.dump(files,f,indent=2);f.write('\n')
        print(f'{len(files)} cooked file entries; verify full cross-root dependency closure separately.');return 0
    except (OSError,ValueError) as e:print(str(e),file=sys.stderr);return 2
if __name__=='__main__':raise SystemExit(main())
