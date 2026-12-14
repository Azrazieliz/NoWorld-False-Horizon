#!/usr/bin/env python3
"""Import actual generated/acquired source assets using a pinned existing Editor.

This is the materialization stage of the existing native collection pipeline.
It neither generates substitute artwork nor builds, cooks or installs anything.
"""
import argparse
import math
import os
import re
import subprocess
import sys
import uuid
from pathlib import Path

from compile_definitions import (LOCK_PATH, claim_output, claim_idle_worker, authorize_worker,
                                 digest, native_output_root, pinned_file, read, require)
from seal_artifact_plan import publish_new_json

CONTRACT_PATH = Path(__file__).resolve().parents[1] / 'native' / 'native_asset_contract.py'
sys.path.insert(0, str(CONTRACT_PATH.parent))
from native_asset_contract import (conversion_record, declared_outputs, same_json, validate_android_plan,
                                   validate_motion_settings, verify_android_output, verify_converted_output)


def read_proof(path, stamp):
    proof, observed = read(path)
    require(stamp == observed, 'Conversion receipt changed after validation')
    return proof


def load_plan(path):
    plan, stamp = read(path)
    require(plan.get('schema') == 'noworld.native-asset-import/1' and
            isinstance(plan.get('package_id'), str) and plan['package_id'] and
            type(plan.get('version')) is int and plan['version'] > 0 and
            isinstance(plan.get('output_root'), str) and
            re.fullmatch(r'/Game/NoWorld/Packages/[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)+', plan['output_root']),
            'An exact package revision and isolated native asset subtree are required')
    require(isinstance(plan.get('assets'), list) and plan['assets'] and
            isinstance(plan.get('sources'), list) and plan['sources'], 'No actual import sources or outputs')
    sources = {}
    for row in plan['sources']:
        source = pinned_file(row['path'], row['sha256'])
        require(str(source) == row['path'] and source not in sources, 'Import sources must have unique absolute paths')
        sources[source] = row['sha256']
    names = set()
    by_name = {str(source): value for source, value in sources.items()}
    for row in plan['assets']:
        name = row.get('relative_path')
        require(isinstance(name, str) and re.fullmatch(r'[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)*', name) and
                name.casefold() not in names, 'Import outputs must be unique exact native package names')
        require(row.get('kind') in ('Texture2D', 'SoundWave', 'StaticMesh', 'MaterialInstanceConstant',
                                   'SkeletalMesh', 'AnimSequence') and
                isinstance(row.get('settings'), dict), 'Unsupported actual native import kind or missing settings')
        validate_motion_settings(row)
        for output_name, _ in declared_outputs(row):
            require(output_name.casefold() not in names, 'Import output collides with an explicit skeleton output')
            names.add(output_name.casefold())
        source = Path(row['source']['path'])
        require(source in sources and row['source']['sha256'] == sources[source],
                'Each import must reference byte-pinned source data')
        conversion_record(row, plan['output_root'], by_name, read_proof)
        formats = {'Texture2D': {'.png', '.tga', '.jpg', '.jpeg', '.bmp', '.exr'},
                   'SoundWave': {'.wav'}, 'StaticMesh': {'.fbx'}, 'MaterialInstanceConstant': {'.json'},
                   'SkeletalMesh': {'.fbx'}, 'AnimSequence': {'.fbx'}}
        require(source.suffix.lower() in formats[row['kind']], 'Source format requires another real adapter')
    validate_android_plan(plan)
    return plan, stamp


def recover(plan, stamp, receipt, project):
    validate_android_plan(plan)
    data, _ = read(receipt)
    require(data.get('schema') == 'noworld.native-asset-import-receipt/1' and
            data.get('plan_sha256') == stamp and data.get('package_id') == plan['package_id'] and
            data.get('version') == plan['version'] and data.get('sources') == plan['sources'] and
            data.get('project') == str(project) and data.get('cooked') is False and data.get('installed') is False,
            'Import receipt does not identify this exact source operation')
    root = native_output_root(plan, project)
    expected = {}
    for row in plan['assets']:
        for name, kind in declared_outputs(row):
            package = plan['output_root'] + '/' + name
            expected[package + '.' + package.rsplit('/', 1)[1]] = (root / (name + '.uasset'), row, kind)
    seen = set()
    for row in data['outputs']:
        require(row.get('asset') in expected and row['asset'] not in seen, 'Unknown or duplicate import output')
        path, source_row, kind = expected[row['asset']]
        require(pinned_file(row['path'], row['sha256']) == path and row['kind'] == kind and
                row.get('conversion') == source_row.get('conversion') and
                row['source'] == source_row['source'] and same_json(row['settings'], source_row['settings']) and
                row['bytes'] == str(path.stat().st_size), 'Imported asset differs from its actual source mapping')
        if kind != 'Skeleton' and 'android' in source_row:
            require(same_json(row['android'], source_row['android']), 'Android production policy changed')
            verify_android_output(source_row, row['asset'], row['android_observation'])
        else:
            require('android' not in row and 'android_observation' not in row,
                    'Unprofiled outputs and companion skeletons cannot claim optimized resources')
        if kind != 'Skeleton' and 'conversion' in source_row:
            binding = source_row['conversion']
            verify_converted_output(read_proof(Path(binding['path']), binding['sha256']), row.get('native_evidence'))
        if kind in ('SkeletalMesh', 'AnimSequence'):
            evidence = row.get('native_evidence')
            settings = source_row['settings']
            skeleton = settings['skeleton']
            if kind == 'SkeletalMesh':
                skeleton = skeleton.get('existing') or (plan['output_root'] + '/' + skeleton['create'] +
                                                        '.' + skeleton['create'].rsplit('/', 1)[-1])
            require(isinstance(evidence, dict) and evidence.get('skeleton') == skeleton,
                    'Native import receipt lost its actual skeleton binding')
            if kind == 'SkeletalMesh':
                require(sorted(name.casefold() for name in evidence.get('morph_targets', [])) ==
                        sorted(name.casefold() for name in settings['expected_morph_targets']) and
                        evidence.get('physics_asset') == settings['physics_asset'] and
                        len(evidence.get('material_slots', [])) == len(settings['material_slots']),
                        'Native skeletal evidence differs from source-bound outputs')
            else:
                duration = evidence.get('duration_seconds')
                require(sorted(name.casefold() for name in evidence.get('bone_tracks', [])) ==
                        sorted(name.casefold() for name in settings['expected_bone_tracks']) and
                        type(duration) in (float, int) and math.isfinite(duration) and duration >= 0 and
                        type(evidence.get('sampled_keys')) is int and evidence['sampled_keys'] > 0 and
                        type(evidence.get('sampled_frames')) is int and evidence['sampled_frames'] >= 0,
                        'Native motion evidence does not retain actual source samples')
        seen.add(row['asset'])
    require(seen == set(expected), 'The import collection is incomplete')
    files = set()
    packages = set()
    for row in data['source_package_inputs']:
        path = pinned_file(row['path'], row['sha256'])
        require(path in {pair[0] for pair in expected.values()} and path not in files,
                'Import receipt contains an unowned source package')
        packages.add(path)
        files.add(path)
    require(packages == {pair[0] for pair in expected.values()}, 'Import package inventory differs from outputs')
    for row in data['source_native_sidecar_inputs']:
        path = pinned_file(row['path'], row['sha256'])
        stem = path.with_suffix('')
        if path.name.endswith('.m.ubulk'):
            stem = stem.with_suffix('')
        require(path.is_relative_to(root) and path not in files and
                path.suffix in ('.uexp', '.ubulk', '.uptnl') and stem.with_suffix('.uasset') in packages,
                'Import sidecar does not belong to an actual imported package')
        files.add(path)
    disk = set()
    for path in root.rglob('*'):
        require(not path.is_symlink(), 'Imported native output cannot use symlink aliases')
        if path.is_file():
            disk.add(path)
    require(disk == files, 'The isolated import subtree differs from the completed receipt')
    for row in plan['sources']:
        pinned_file(row['path'], row['sha256'])
    return data


def produce(editor, editor_sha256, project, project_sha256, module_manifest, manifest_sha256,
            module, module_sha256, plan_path, receipt, timeout=None):
    require(timeout is None or (type(timeout) in (float, int) and math.isfinite(timeout) and timeout > 0),
            'Import timeout must be finite and positive')
    editor = pinned_file(editor, editor_sha256)
    project = pinned_file(project, project_sha256)
    require(project.name == 'OfflineGame.uproject' and read(project)[0].get('EngineAssociation') == '5.8',
            'The existing NoWorld Unreal 5.8 source project is required')
    module_manifest = pinned_file(module_manifest, manifest_sha256)
    module = pinned_file(module, module_sha256)
    manifest, _ = read(module_manifest)
    require(manifest.get('BuildId') and manifest.get('Modules', {}).get('OfflineGame') == module.name and
            module_manifest.name == 'UnrealEditor.modules' and module.parent == module_manifest.parent and
            module.parent.parent == project.parent / 'Binaries', 'The existing compiled game module does not match this project')
    plan_path = Path(plan_path).resolve(strict=True)
    plan, stamp = load_plan(plan_path)
    receipt = Path(receipt).absolute()
    require(not receipt.is_symlink() and receipt.parent.resolve() == receipt.parent,
            'The immutable import receipt cannot use a symlink alias')
    runner = Path(__file__).resolve().parents[1] / 'native' / 'import_source_assets.py'
    runner_hash = digest(runner)
    command = [str(editor), str(project), '-run=pythonscript', '-script=' + str(runner),
               '-unattended', '-nop4', '-NullRHI', '-NoSound', '-nosplash', '-stdout', '-FullStdOutLogOutput']
    record = {'command': command, 'plan_sha256': stamp, 'runner_sha256': runner_hash,
              'contract_sha256': digest(CONTRACT_PATH), 'worker_lock_sha256': digest(LOCK_PATH),
              'producer_sha256': digest(Path(__file__)), 'editor_sha256': editor_sha256,
              'project_sha256': project_sha256, 'module_manifest_sha256': manifest_sha256, 'module_sha256': module_sha256}
    command_path = receipt.with_suffix(receipt.suffix + '.command.json')
    with claim_output(project, plan['output_root']):
        with claim_idle_worker(project, plan['output_root']) as authorization:
            root = native_output_root(plan, project)
            if receipt.exists():
                require(read(command_path)[0] == record, 'Completed import used different source or production tools')
                return recover(plan, stamp, receipt, project)
            require(not root.exists() or not any(root.rglob('*')),
                    'Unreceipted import output exists. Preserve it and use a clean isolated source workspace.')
            receipt.parent.mkdir(parents=True, exist_ok=True)
            try:
                publish_new_json(record, command_path)
            except FileExistsError:
                require(read(command_path)[0] == record, 'Unfinished import came from different source or tools')
            log_path = receipt.with_suffix(receipt.suffix + '.editor.' + uuid.uuid4().hex + '.log')
            environment = dict(os.environ, NOWORLD_ASSET_IMPORT_PLAN=str(plan_path),
                               NOWORLD_ASSET_IMPORT_RECEIPT=str(receipt), NOWORLD_ASSET_IMPORT_PROJECT=str(project),
                               NOWORLD_ASSET_IMPORT_PLAN_SHA256=stamp)
            environment['NOWORLD_NATIVE_WORKER_TOKEN'] = authorize_worker(authorization)
        with log_path.open('xb') as log:
            result = subprocess.run(command, cwd=project.parent, env=environment,
                                    stdout=log, stderr=subprocess.STDOUT, timeout=timeout, check=False)
        with claim_idle_worker(project, plan['output_root']):
            require(result.returncode == 0 and receipt.is_file(), 'Native import did not complete; inspect ' + str(log_path))
            for path, expected in ((editor, editor_sha256), (project, project_sha256), (module, module_sha256),
                                   (module_manifest, manifest_sha256), (plan_path, stamp), (runner, runner_hash),
                                   (CONTRACT_PATH, record['contract_sha256']),
                                   (LOCK_PATH, record['worker_lock_sha256']),
                                   (Path(__file__), record['producer_sha256'])):
                pinned_file(path, expected)
            return recover(plan, stamp, receipt, project)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('editor', 'project', 'module-manifest', 'module'):
        parser.add_argument('--' + name, required=True)
        parser.add_argument('--' + name + '-sha256', required=True)
    parser.add_argument('--plan', required=True)
    parser.add_argument('--receipt', required=True)
    parser.add_argument('--timeout-seconds', type=float)
    args = parser.parse_args()
    data = produce(args.editor, args.editor_sha256, args.project, args.project_sha256,
                   args.module_manifest, args.module_manifest_sha256, args.module, args.module_sha256,
                   args.plan, args.receipt, args.timeout_seconds)
    print(__import__('json').dumps({'receipt': str(Path(args.receipt).resolve()), 'native_assets': len(data['outputs']),
                                 'cooked': False, 'installed': False, 'device_qualified': False}, indent=2))


if __name__ == '__main__':
    main()
