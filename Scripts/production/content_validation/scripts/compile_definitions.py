#!/usr/bin/env python3
"""Compile an immutable native definition collection with an existing Editor binary.

This program produces assets. It does not compile C++, cook, install content,
modify game saves, or equate source output with device/visual qualification.
"""
import argparse
import hashlib
import json
import math
import os
import re
import subprocess
from contextlib import contextmanager
from pathlib import Path


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    value = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            value.update(block)
    return value.hexdigest()


def read(path):
    def fields(items):
        value = {}
        for key, item in items:
            require(key not in value, 'Duplicate JSON field: ' + key)
            value[key] = item
        return value

    def nonfinite(value):
        raise ValueError('Nonfinite JSON value: ' + value)

    data = path.read_bytes()
    return json.loads(data.decode('utf-8-sig'), object_pairs_hook=fields,
                      parse_constant=nonfinite), hashlib.sha256(data).hexdigest()


def pinned_file(path, expected):
    require(isinstance(expected, str) and re.fullmatch('[0-9a-f]{64}', expected),
            'An exact lowercase SHA256 is required')
    path = Path(path).resolve(strict=True)
    require(path.is_file() and digest(path) == expected, 'Pinned file changed: ' + str(path))
    return path


@contextmanager
def claim_output(project, native_root):
    # Different receipt names can still address the same Unreal object paths.
    # The OS releases this lock if the worker exits before publishing a receipt.
    directory = project.parent / 'Saved' / 'NativeDefinitionProduction'
    directory.mkdir(parents=True, exist_ok=True)
    key = hashlib.sha256(native_root.casefold().encode('utf-8')).hexdigest()
    with (directory / (key + '.lock')).open('a+b') as handle:
        if os.name == 'nt':
            import msvcrt
            msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield


def recover(plan, plan_hash, receipt, project):
    data, _ = read(receipt)
    require(data.get('schema') == 'noworld.native-definitions-receipt/1' and
            data.get('plan_sha256') == plan_hash and
            data.get('package_id') == plan['package_id'] and data.get('version') == plan['version'] and
            data.get('sources') == plan['sources'], 'Receipt does not identify this exact source plan')
    require(isinstance(data.get('outputs'), list) and data['outputs'], 'No actual produced native assets')
    root = (project.parent / 'Content' / plan['output_root'].removeprefix('/Game/')).resolve()
    names = [row['asset_name'] for row in plan['definitions']] + [plan['bundle_name']]
    expected = {plan['output_root'] + '/' + name + '.' + name: root / (name + '.uasset') for name in names}
    require(len(expected) == len(names), 'The native plan contains duplicate output names')
    seen = set()
    for row in data['outputs']:
        path = pinned_file(row['path'], row['sha256'])
        object_path = row['asset']
        require(expected.get(object_path) == path and object_path not in seen and
                row['bytes'] == str(path.stat().st_size), 'Output is outside its isolated native root or changed')
        seen.add(object_path)
    require(seen == set(expected) and
            data['bundle_asset'] == plan['output_root'] + '/' + plan['bundle_name'] + '.' + plan['bundle_name'],
            'Native collection is incomplete or has a different root bundle')
    for source in plan['sources']:
        pinned_file(source['path'], source['sha256'])
    return data


def produce(editor, editor_sha256, project, project_sha256, module_manifest, manifest_sha256,
            module, module_sha256, plan_path, receipt, timeout=None):
    editor = pinned_file(editor, editor_sha256)
    project = pinned_file(project, project_sha256)
    require(project.name == 'OfflineGame.uproject' and read(project)[0].get('EngineAssociation') == '5.8',
            'The existing NoWorld Unreal 5.8 project is required')
    module_manifest = pinned_file(module_manifest, manifest_sha256)
    module = pinned_file(module, module_sha256)
    manifest, _ = read(module_manifest)
    require(manifest.get('BuildId') and manifest.get('Modules', {}).get('OfflineGame') == module.name and
            module.parent == module_manifest.parent and module_manifest.name == 'UnrealEditor.modules' and
            module.parent.parent == project.parent / 'Binaries',
            'The compiled game module must match the selected project’s actual Editor manifest')
    plan_path = Path(plan_path).resolve(strict=True)
    plan, plan_hash = read(plan_path)
    require(plan.get('schema') == 'noworld.native-definitions/1' and
            isinstance(plan.get('definitions'), list) and isinstance(plan.get('sources'), list) and plan['sources'] and
            isinstance(plan.get('output_root'), str) and
            re.fullmatch(r'/Game/NoWorld/Packages/[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)*', plan['output_root']),
            'Invalid native definition source plan')
    for source in plan['sources']:
        pinned_file(source['path'], source['sha256'])
    receipt = Path(receipt).resolve()
    runner = Path(__file__).resolve().parents[1] / 'native' / 'compile_definition_collection.py'
    runner_hash = digest(runner)
    environment = dict(os.environ, NOWORLD_DEFINITION_PLAN=str(plan_path),
                       NOWORLD_DEFINITION_RECEIPT=str(receipt))
    command = [str(editor), str(project), '-run=pythonscript', '-script=' + str(runner),
               '-unattended', '-nop4', '-NullRHI', '-NoSound', '-nosplash', '-stdout', '-FullStdOutLogOutput']
    log_path = receipt.with_suffix(receipt.suffix + '.editor.log')
    command_path = receipt.with_suffix(receipt.suffix + '.command.json')
    command_record = {'command': command, 'plan_sha256': plan_hash, 'runner_sha256': runner_hash,
                      'editor_sha256': editor_sha256, 'project_sha256': project_sha256,
                      'module_manifest_sha256': manifest_sha256, 'module_sha256': module_sha256}
    with claim_output(project, plan['output_root']):
        if receipt.exists():
            recorded, _ = read(command_path)
            require(recorded == command_record, 'The completed collection came from another worker, project or compiler input')
            return recover(plan, plan_hash, receipt, project)
        receipt.parent.mkdir(parents=True, exist_ok=True)
        with command_path.open('x', encoding='utf-8') as output:
            json.dump(command_record, output, ensure_ascii=False, indent=2, allow_nan=False)
            output.flush()
            os.fsync(output.fileno())
        with log_path.open('xb') as log:
            result = subprocess.run(command, cwd=project.parent, env=environment,
                                    stdout=log, stderr=subprocess.STDOUT, timeout=timeout, check=False)
        require(result.returncode == 0, 'Unreal definition production failed; inspect ' + str(log_path))
        require(receipt.is_file(), 'Editor exited without a completed native collection receipt')
        pinned_file(editor, editor_sha256)
        pinned_file(project, project_sha256)
        pinned_file(module_manifest, manifest_sha256)
        pinned_file(module, module_sha256)
        require(digest(runner) == runner_hash and digest(plan_path) == plan_hash,
                'The production program or source plan changed during execution')
        return recover(plan, plan_hash, receipt, project)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('editor', 'project', 'module-manifest', 'module'):
        parser.add_argument('--' + name, required=True)
        parser.add_argument('--' + name + '-sha256', required=True)
    parser.add_argument('--plan', required=True)
    parser.add_argument('--receipt', required=True)
    parser.add_argument('--timeout-seconds', type=float)
    args = parser.parse_args()
    require(args.timeout_seconds is None or (math.isfinite(args.timeout_seconds) and args.timeout_seconds > 0),
            'Timeout must be finite and positive')
    output = produce(args.editor, args.editor_sha256, args.project, args.project_sha256,
                     args.module_manifest, args.module_manifest_sha256, args.module, args.module_sha256,
                     args.plan, args.receipt, args.timeout_seconds)
    print(json.dumps({'receipt': str(Path(args.receipt).resolve()), 'bundle': output['bundle_asset'],
                      'native_assets': len(output['outputs']), 'cooked': False,
                      'installed': False, 'device_qualified': False}, indent=2))


if __name__ == '__main__':
    main()
