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
import sys
import uuid
from pathlib import Path
from seal_artifact_plan import publish_new_json

LOCK_PATH = Path(__file__).resolve().parents[1] / 'native' / 'native_production_lock.py'
sys.path.insert(0, str(LOCK_PATH.parent))
from native_production_lock import claim_output, claim_idle_worker, authorize_worker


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


def native_output_root(plan, project):
    root = project.parent / 'Content' / plan['output_root'].removeprefix('/Game/')
    require(root.resolve() == root, 'The native output root cannot be a symlink alias')
    return root


def recover(plan, plan_hash, receipt, project):
    data, _ = read(receipt)
    require(data.get('schema') == 'noworld.native-definitions-receipt/1' and
            data.get('plan_sha256') == plan_hash and
            data.get('package_id') == plan['package_id'] and data.get('version') == plan['version'] and
            data.get('sources') == plan['sources'], 'Receipt does not identify this exact source plan')
    require(isinstance(data.get('outputs'), list) and data['outputs'], 'No actual produced native assets')
    root = native_output_root(plan, project)
    names = [row['asset_name'] for row in plan['definitions']] + [plan['bundle_name']]
    expected = {plan['output_root'] + '/' + name + '.' + name: root / (name + '.uasset') for name in names}
    require(len(expected) == len(names), 'The native plan contains duplicate output names')
    seen = set()
    output_hashes = {}
    for row in data['outputs']:
        path = pinned_file(row['path'], row['sha256'])
        object_path = row['asset']
        require(expected.get(object_path) == path and object_path not in seen and
                row['bytes'] == str(path.stat().st_size), 'Output is outside its isolated native root or changed')
        seen.add(object_path)
        output_hashes[path] = row['sha256']
    require(seen == set(expected) and
            data['bundle_asset'] == plan['output_root'] + '/' + plan['bundle_name'] + '.' + plan['bundle_name'],
            'Native collection is incomplete or has a different root bundle')
    for source in plan['sources']:
        pinned_file(source['path'], source['sha256'])
    packages = data.get('source_package_inputs')
    require(isinstance(packages, list) and packages, 'Native receipt lacks its actual owning source packages')
    package_files = {}
    for source in packages:
        path = pinned_file(source['path'], source['sha256'])
        require(path.is_relative_to(root) and path not in package_files and path.suffix in ('.uasset', '.umap'),
                'Native source graph includes an unowned or duplicate source package')
        package_files[path] = source['sha256']
    sidecar_files = set()
    require(isinstance(data.get('source_native_sidecar_inputs'), list), 'Missing exact native sidecar source evidence')
    for source in data['source_native_sidecar_inputs']:
        path = pinned_file(source['path'], source['sha256'])
        stem = path.with_suffix('')
        if path.name.endswith('.m.ubulk'):
            stem = stem.with_suffix('')
        require(path.suffix in ('.uexp', '.ubulk', '.uptnl') and path not in sidecar_files and
                (stem.with_suffix('.uasset') in package_files or stem.with_suffix('.umap') in package_files),
                'Native source graph includes an unowned or duplicate source sidecar')
        sidecar_files.add(path)
    disk_packages, disk_sidecars = set(), set()
    for path in root.rglob('*'):
        require(not path.is_symlink(), 'Recovered native assets cannot use symlink aliases: ' + str(path))
        if not path.is_file():
            continue
        if path.suffix.lower() in ('.uasset', '.umap'):
            disk_packages.add(path)
        if path.suffix.lower() in ('.uexp', '.ubulk', '.uptnl'):
            disk_sidecars.add(path)
    require(disk_packages == set(package_files) and disk_sidecars == sidecar_files and
            all(package_files.get(path) == stamp for path, stamp in output_hashes.items()),
            'The owning source root and actual compilation outputs differ from the retained native package evidence')
    graph = data.get('source_asset_graph')
    expected_packages = {plan['output_root'] + '/' + path.relative_to(root).with_suffix('').as_posix()
                         for path in package_files}
    graphs = (graph, data.get('source_imports_outside_game'), data.get('source_editor_only_imports'))
    require(len(expected_packages) == len(package_files) and
            all(isinstance(edges, dict) and set(edges) == expected_packages for edges in graphs) and
            isinstance(data.get('definition_descriptors'), dict), 'Native source evidence coverage differs from actual packages')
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
    receipt = Path(receipt).absolute()
    require(not receipt.is_symlink() and receipt.parent.resolve() == receipt.parent,
            'The immutable definition receipt cannot use a symlink alias')
    runner = Path(__file__).resolve().parents[1] / 'native' / 'compile_definition_collection.py'
    runner_hash = digest(runner)
    environment = dict(os.environ, NOWORLD_DEFINITION_PLAN=str(plan_path),
                       NOWORLD_DEFINITION_RECEIPT=str(receipt), NOWORLD_DEFINITION_PROJECT=str(project),
                       NOWORLD_DEFINITION_PLAN_SHA256=plan_hash)
    command = [str(editor), str(project), '-run=pythonscript', '-script=' + str(runner),
               '-unattended', '-nop4', '-NullRHI', '-NoSound', '-nosplash', '-stdout', '-FullStdOutLogOutput']
    log_path = receipt.with_suffix(receipt.suffix + '.editor.log')
    command_path = receipt.with_suffix(receipt.suffix + '.command.json')
    command_record = {'command': command, 'plan_sha256': plan_hash, 'runner_sha256': runner_hash,
                      'worker_lock_sha256': digest(LOCK_PATH),
                      'editor_sha256': editor_sha256, 'project_sha256': project_sha256,
                      'module_manifest_sha256': manifest_sha256, 'module_sha256': module_sha256}
    outputs = [row['asset_name'] for row in plan['definitions']] + [plan['bundle_name']]
    require(all(isinstance(name, str) and name and not any(delimiter in name for delimiter in '/\\.')
                for name in outputs), 'Native definition output names must identify exact package files')
    with claim_output(project, plan['output_root']):
        with claim_idle_worker(project, plan['output_root']) as authorization:
            output_root = native_output_root(plan, project)
            if receipt.exists():
                recorded, _ = read(command_path)
                require(recorded == command_record, 'The completed collection came from another worker, project or compiler input')
                return recover(plan, plan_hash, receipt, project)
            receipt.parent.mkdir(parents=True, exist_ok=True)
            require(not any((output_root / (name + '.uasset')).exists() for name in outputs),
                    'Unreceipted native output already exists. Use a clean isolated source workspace for this collection.')
            try:
                publish_new_json(command_record, command_path)
            except FileExistsError:
                recorded, _ = read(command_path)
                require(recorded == command_record, 'An unfinished attempt came from another worker, project or compiler input')
            if log_path.exists():
                log_path = receipt.with_suffix(receipt.suffix + '.editor.' + uuid.uuid4().hex + '.log')
            environment['NOWORLD_NATIVE_WORKER_TOKEN'] = authorize_worker(authorization)
        with log_path.open('xb') as log:
            result = subprocess.run(command, cwd=project.parent, env=environment,
                                    stdout=log, stderr=subprocess.STDOUT, timeout=timeout, check=False)
        with claim_idle_worker(project, plan['output_root']):
            require(result.returncode == 0, 'Unreal definition production failed; inspect ' + str(log_path))
            require(receipt.is_file(), 'Editor exited without a completed native collection receipt')
            pinned_file(editor, editor_sha256)
            pinned_file(project, project_sha256)
            pinned_file(module_manifest, manifest_sha256)
            pinned_file(module, module_sha256)
            require(digest(runner) == runner_hash and digest(plan_path) == plan_hash and
                    digest(LOCK_PATH) == command_record['worker_lock_sha256'],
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
