#!/usr/bin/env python3
"""Produce independent Android Paks from reviewed native package recipes."""

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path, PurePosixPath

from cooked_inventory import collect_inventory, package_root
from cooked_registry_contract import REGISTRY_SUFFIX, registry_logical_path
from package_cooked import build_pak
from seal_artifact_plan import publish_new_json, publish_validated_plan, seal_plan
from validate import (
    array, check_dependency_pins, cid, digest, integer, inventory, manifest, obj,
    object_package, package_dependencies, read_json, read_pinned_json, require, safe_file, sha, topo,
    validate_asterion, validate_plan, dependency_transition, validate_dependency_transition,
)


TARGET = 'Android_ASTC'
RELEASE_DIGESTS = ('apk_sha256', 'engine_build_id_sha256', 'release_registry_sha256',
                   'base_inventory_sha256')
EVIDENCE_FIELDS = ('manifest', 'inventory', 'definitions', 'asset_graph', 'provenance',
                   'cooked_input_receipt', 'cooked_registry_file', 'pak_verification', 'artifact')


def input_key(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(',', ':'),
                                     allow_nan=False).encode('utf-8')).hexdigest()


def hash_files(root, paths):
    return {path: digest(safe_file(root, path)) for path in sorted(set(paths))}


def pinned_inputs(root, pins):
    pins = obj(pins, 'immutable input pins')
    require(pins and all(sha(value) for value in pins.values()), 'SHA-256 input pins required')
    require(hash_files(root, pins) == pins, 'a pinned input is missing or has changed')
    return pins


def native_tool(spec):
    spec = obj(spec, 'native tool')
    path = Path(spec['path']).resolve(strict=True)
    require(path.is_file() and sha(spec['sha256']) and digest(path) == spec['sha256'],
            'native tool differs from its verified bytes: ' + str(path))
    return path, spec['sha256']


def output_files(root, package):
    return hash_files(root, [package[field] for field in EVIDENCE_FIELDS])


def cook_inputs(job):
    project = Path(job['project']).resolve(strict=True)
    require(project.name == 'OfflineGame.uproject' and project.is_file() and
            read_json(project).get('EngineAssociation') == '5.8', 'matching NoWorld 5.8 cook project required')
    workspace = project.parent
    native_pins = pinned_inputs(workspace, job['cook_inputs'])
    require(project.name in native_pins, 'pin the exact project file')
    editor_modules = []
    for path, digest_value in native_pins.items():
        candidate = PurePosixPath(path)
        if not path.startswith('Binaries/') or candidate.name != 'UnrealEditor.modules':
            continue
        modules = read_pinned_json(safe_file(workspace, path), digest_value, 'Editor module manifest changed')
        module = modules.get('Modules', {}).get('OfflineGame')
        require(modules.get('BuildId') and isinstance(module, str) and
                (candidate.parent / module).as_posix() in native_pins and
                re.fullmatch(r'[A-Za-z0-9._-]+\.(?:dll|so)', module),
                'pin the compiled OfflineGame module selected by its Editor manifest')
        editor_modules.append(module)
    require(len(editor_modules) == 1, 'pin one exact precompiled UnrealEditor.modules for this worker')
    content = (workspace / 'Content').resolve(strict=True)
    require(content.parent == workspace, 'cook workspaces must own their Content directory')
    roots = array(job.get('roots'), 'cook roots')
    require(roots, 'at least one native cook root required')
    directories = [package_root(content, root) for root in roots]
    require(len({root.casefold() for root in roots}) == len(roots), 'duplicate cook roots')
    for directory in directories:
        native_files = []
        for path in directory.rglob('*'):
            require(not path.is_symlink(), 'symlink in optional source root: ' + str(path))
            if not path.is_file():
                continue
            relative = path.relative_to(workspace).as_posix()
            require(relative in native_pins, 'unreceipted native source input: ' + relative)
            if path.suffix in ('.uasset', '.umap'):
                with path.open('rb') as source:
                    require(source.read(8) != b'version ', 'hydrate Git LFS content before cooking: ' + relative)
                native_files.append(path)
        require(native_files, 'no hydrated native packages in cook root: ' + str(directory))
    return project, directories, native_pins


def collect_plan(path):
    data = read_json(path)
    root = path.parent
    require(data.get('kit_schema') == 1, 'unsupported artifact plan contract')
    release = obj(data.get('release'), 'release')
    require(release.get('fixture') is False and release.get('target_platform') == TARGET and
            release.get('container_format') == 'pak' and release.get('engine_association') == '5.8' and
            release.get('native_reference_contract') in ('cooked_registry_v1', 'cooked_registry_v2') and
            all(isinstance(release.get(field), str) and re.fullmatch(r'[0-9a-f]{40}', release[field])
                for field in ('source_commit', 'source_tree')), 'exact Android release metadata required')
    baseline = pinned_inputs(root, data['release_inputs'])
    for field, stamp in zip(('apk', 'engine_build_id_file', 'release_registry', 'base_inventory'), RELEASE_DIGESTS):
        require(release[field] in baseline, 'missing release input pin for ' + field)
        require(stamp not in release or release[stamp] == baseline[release[field]], 'release digest mismatch')
        release[stamp] = baseline[release[field]]
    base = read_pinned_json(safe_file(root, release['base_inventory']), release['base_inventory_sha256'],
                            'base inventory changed while loading')
    inventory(base, False)

    jobs = {}
    versions = {}
    dependencies = {}
    retained_plans = {}
    for item in array(data.get('packages'), 'packages'):
        item = obj(item, 'package recipe')
        pid = item.get('package_id')
        require(cid(pid) and pid not in jobs and integer(item.get('version')), 'invalid or duplicate package revision')
        if 'retained_plan' in item:
            require('dependency_transition_from' not in item,'retained bytes cannot introduce a dependency change')
            retained = safe_file(root, item['retained_plan'])
            require(retained.parent == root, 'retained plans must use the same evidence root')
            if retained not in retained_plans:
                _, plan = validate_plan(retained, 'artifact', return_plan=True)
                require(all(release[field] == plan['release'][field] for field in
                            (*RELEASE_DIGESTS, 'source_commit', 'source_tree')), 'retained release baseline differs')
                retained_plans[retained] = {row['package_id']: row for row in plan['packages']}
            retained_item = retained_plans[retained].get(pid)
            require(retained_item and retained_item['version'] == item['version'], 'exact retained revision unavailable')
            package = retained_item
            job = None
        else:
            package = {field: item[field] for field in ('package_id', 'version', 'mount_order', 'definitions',
                                                        'asset_graph', 'provenance', 'dependencies', 'fixture')}
            require(package['fixture'] is False and integer(package['mount_order'], 0, 100), 'real package required')
            inputs = pinned_inputs(root, item['evidence_inputs'])
            for field in ('manifest', 'definitions', 'asset_graph', 'provenance'):
                require(item[field] in inputs, 'must pin the exact package ' + field)
            draft = read_pinned_json(safe_file(root, item['manifest']), inputs[item['manifest']],
                                     'manifest draft changed while loading')
            bundles, regions = manifest(draft)
            require(bundles or regions, 'package needs an executable bundle or native World')
            require(package_dependencies(draft.get('dependencies', []), pid) ==
                    package_dependencies(package['dependencies'], pid), 'manifest and recipe dependencies differ')
            require('cooked_registry' not in draft, 'use an unsigned manifest draft without cooked registry evidence')
            require('dependency_transition' not in draft,
                    'derive dependency changes from dependency_transition_from, not hand-written predecessor fields')
            if 'dependency_transition_from' in item:
                name = item['dependency_transition_from']
                require(isinstance(name, str) and name in inputs and
                        release['native_reference_contract'] == 'cooked_registry_v2',
                        'an edge transition needs a pinned preceding plan and strict cooked closure')
                predecessor = safe_file(root, name)
                require(predecessor.parent == root and digest(predecessor) == inputs[name],
                        'the preceding graph must share this immutable evidence root')
                _, plan = validate_plan(predecessor, 'artifact', return_plan=True)
                require(digest(predecessor) == inputs[name] and plan['release'] == release,
                        'the migration predecessor or APK release changed during review')
                prior = {row['package_id']: row for row in plan['packages']}
                draft.setdefault('dependencies', [])
                draft['dependency_transition'] = dependency_transition(prior, pid, package['version'], package['dependencies'])
                validate_dependency_transition(dict(draft, cooked_registry={'contract': 'cooked_registry_v2'}),
                                               pid, package['version'])
            provenance = read_pinned_json(safe_file(root, package['provenance']), inputs[package['provenance']],
                                          'Asterion provenance changed while loading')
            validate_asterion(provenance, root, release, 'artifact')
            job = obj(item['cook'], 'cook recipe')
            project, directories, source_inputs = cook_inputs(job)
            maps = sorted({object_package(level, True, True) for level in regions.values()} |
                          {object_package(level, True, True) for level in array(job.get('maps', []), 'cook maps')})
            roots = job['roots']
            declared_paths = maps + [object_package(path, True) for path in bundles]
            require(all(any(path.startswith(prefix + '/') for prefix in roots) for path in declared_paths),
                    'every declared map and bundle must be within its owning cook root')
            job = {'project': project, 'directories': directories, 'roots': roots, 'maps': maps,
                   'source_inputs': source_inputs, 'inputs': inputs, 'draft': draft}
        versions[pid] = package['version']
        dependencies[pid] = package_dependencies(package['dependencies'], pid)
        jobs[pid] = (package, job)
    require(jobs, 'empty production collection')
    order = topo(versions, {pid: [(row['package_id'], row['minimum_version']) for row in edges]
                            for pid, edges in dependencies.items()}, 'package')
    for edges in dependencies.values():
        for edge in edges:
            require('exact_version' not in edge or edge['exact_version'] == versions[edge['package_id']],
                    'exact dependency version unavailable: ' + edge['package_id'])
    return data, release, base, jobs, versions, dependencies, order


def run_cook(editor, job, attempt):
    sandbox = attempt / 'cook'
    command = [str(editor), str(job['project']), '-run=Cook', '-TargetPlatform=' + TARGET,
               '-OutputDir=' + str(sandbox / '[Platform]'), '-NoDefaultMaps', '-NoGameAlwaysCook',
               '-unattended', '-nop4', '-stdout', '-FullStdOutLogOutput']
    command.extend('-CookDir=' + str(directory) for directory in job['directories'])
    if job['maps']:
        command.append('-Map=' + '+'.join(job['maps']))
    publish_new_json(command, attempt / 'cook_command.json')
    with (attempt / 'cook.log').open('xb') as log:
        result = subprocess.run(command, cwd=job['project'].parent, stdout=log, stderr=subprocess.STDOUT)
    require(result.returncode == 0, 'Unreal cook failed. See ' + str(attempt / 'cook.log'))
    platform = sandbox / TARGET
    project_cooked = platform / 'OfflineGame'
    content = project_cooked / 'Content'
    registries = [folder / 'Metadata' / 'DevelopmentAssetRegistry.bin' for folder in (project_cooked, platform)]
    registries = [path for path in registries if path.is_file()]
    require(content.is_dir() and len(registries) == 1,
            'matching Android cook must emit the isolated Content tree and one DevelopmentAssetRegistry.bin')
    return content, registries[0]


def cooked_input_rows(content, files):
    observed = []
    for logical in files:
        path = safe_file(content, logical.removeprefix('/Game/'))
        observed.append({'file': logical, 'size': path.stat().st_size, 'sha256': digest(path)})
    return observed


def cooked_stage(root, store, key, job, package, release, editor):
    for attempt in sorted(store.glob('attempt-*')):
        marker = attempt / 'cook_completed.json'
        if not marker.is_file():
            continue
        evidence = read_json(safe_file(root, marker.relative_to(root).as_posix()))
        if evidence['key'] != key:
            continue
        registry_path = safe_file(root, evidence['registry'])
        content = attempt / 'cook' / TARGET / 'OfflineGame' / 'Content'
        files = collect_inventory(content, job['roots'])
        require(registry_path.is_relative_to(content) and cooked_input_rows(content, files) == evidence['files'],
                'completed cook bytes changed before Pak production')
        return content, registry_path, files, evidence['files']

    attempt = Path(tempfile.mkdtemp(prefix='attempt-', dir=store))
    require(digest(editor[0]) == editor[1], 'pinned Unreal Editor binary changed before cook')
    content, registry = run_cook(editor[0], job, attempt)
    require(digest(editor[0]) == editor[1], 'pinned Unreal Editor binary changed during cook')
    pinned_inputs(job['project'].parent, job['source_inputs'])
    pinned_inputs(root, job['inputs'])
    registry_path = content / job['roots'][0].removeprefix('/Game/') / ('Cook' + REGISTRY_SUFFIX)
    registry_logical_path(registry_path.relative_to(content).as_posix())
    require(registry_path.parent.is_dir(), 'cook did not emit the registry-owning package root')
    with registry.open('rb') as source, registry_path.open('xb') as target:
        shutil.copyfileobj(source, target)
    require(digest(registry_path) == digest(registry), 'cooked registry changed while retaining evidence')
    files = collect_inventory(content, job['roots'])
    graph_path = package['asset_graph']
    graph = obj(read_pinned_json(safe_file(root, graph_path), job['inputs'][graph_path],
                                 'native asset graph changed during production'), 'reviewed asset graph')
    main_files = inventory(files)
    require(len(graph) == len(main_files) and {name.casefold() for name in graph} == set(main_files),
            'reviewed asset graph differs from actual cooked package inventory')
    observations = cooked_input_rows(content, files)
    publish_new_json({'key': key, 'registry': registry_path.relative_to(root).as_posix(), 'files': observations},
                     attempt / 'cook_completed.json')
    return content, registry_path, files, observations


def produce_package(root, release, base, package, job, dependencies, tools):
    editor, unrealpak = tools
    baseline = {field: release[field] for field in (*RELEASE_DIGESTS, 'source_commit', 'source_tree')}
    if release['native_reference_contract'] == 'cooked_registry_v2':
        baseline['native_reference_contract'] = release['native_reference_contract']
    if 'dependency_transition' in job['draft']:
        transition = job['draft']['dependency_transition']
        require({row['package_id']: {'version': row['version'], 'sha256': row['pak_sha256'],
                                    'manifest_sha256': row['manifest_sha256']}
                 for row in transition['providers']} == dependencies,
                'dependency provider bytes changed after the compatibility review')
        baseline['dependency_transition'] = transition
    key = input_key({'worker': 1, 'package': package, 'roots': job['roots'], 'maps': job['maps'],
                     'release': baseline, 'source_inputs': job['source_inputs'], 'evidence': job['inputs'],
                     'dependencies': dependencies, 'tools': [editor[1], unrealpak[1]]})
    store = root / 'produced_packages' / input_key(package['package_id']) / str(package['version'])
    require(store.resolve().is_relative_to(root) and all(not path.is_symlink() for path in
            (store, store.parent, store.parent.parent)), 'package output store cannot escape evidence root')
    store.mkdir(parents=True, exist_ok=True)
    marker = store / 'production.json'
    if marker.is_file():
        return recover_package(root, marker, key)

    content, registry_path, files, observations = cooked_stage(root, store, key, job, package, release, editor)
    attempt = Path(tempfile.mkdtemp(prefix='pak-', dir=store))
    relative_registry = registry_path.relative_to(content).as_posix()
    registry_hash = digest(registry_path)
    draft = dict(job['draft'], cooked_registry={'path': relative_registry, 'sha256': registry_hash,
                                                'base_sha256': release['release_registry_sha256']})
    if release['native_reference_contract'] == 'cooked_registry_v2':
        draft['cooked_registry']['contract'] = 'cooked_registry_v2'
    publish_new_json(draft, attempt / 'manifest.json')
    publish_new_json(files, attempt / 'inventory.json')
    require(digest(unrealpak[0]) == unrealpak[1], 'pinned UnrealPak binary changed before packaging')
    audited = build_pak(content, files, base, attempt / 'pak', unrealpak[0])
    require(digest(unrealpak[0]) == unrealpak[1] and audited['input_files'] == observations,
            'UnrealPak or completed cook inputs changed during packaging')
    outputs = {'manifest': attempt / 'manifest.json', 'inventory': attempt / 'inventory.json',
               'cooked_registry_file': registry_path, 'artifact': attempt / 'pak/content.pak',
               'cooked_input_receipt': attempt / 'pak/cooked_input_receipt.json',
               'pak_verification': attempt / 'pak/pak_verification.json'}
    completed = dict(package, **{field: path.relative_to(root).as_posix() for field, path in outputs.items()},
                     sha256=audited['sha256'])
    file_hashes = output_files(root, completed)
    require(file_hashes[completed['artifact']] == completed['sha256'], 'Pak changed after verification')
    try:
        publish_new_json({'key': key, 'package': completed, 'files': file_hashes,
                          'dependencies': dependencies}, marker)
    except FileExistsError:
        return recover_package(root, marker, key)
    return completed


def recover_package(root, marker, key):
    receipt = read_json(safe_file(root, marker.relative_to(root).as_posix()))
    require(receipt['key'] == key, 'a completed revision has different production inputs: ' + str(marker))
    package = receipt['package']
    require(output_files(root, package) == receipt['files'] and
            receipt['files'][package['artifact']] == package['sha256'], 'completed package evidence has changed')
    return package


def produce_collection(recipe, output, execute=False):
    """One reusable collection path for precompiled or newly compiled sources."""
    recipe = Path(recipe).resolve(strict=True)
    output = Path(output).parent.resolve(strict=True) / Path(output).name
    root = recipe.parent
    require(output.parent == root and output != recipe and not output.is_symlink(),
            'collection must have its own path beside the source recipe')
    data, release, base, jobs, versions, dependencies, order = collect_plan(recipe)
    tools = tuple(native_tool(data['tools'][field]) for field in ('editor', 'unrealpak')) if any(
        job for _, job in jobs.values()) else ()
    if not execute:
        return {'status': 'PRODUCTION_PLAN_ONLY', 'dependency_order': order, 'native_execution': False}
    packages = {}
    for pid in order:
        template, job = jobs[pid]
        declared = dependencies[pid]
        exact = {}
        for edge in declared:
            dep = packages[edge['package_id']]
            exact[dep['package_id']] = {'version': dep['version'], 'sha256': dep['sha256'],
                                         'manifest_sha256': digest(safe_file(root, dep['manifest']))}
        check_dependency_pins({pid: declared}, versions, {dep: row['sha256'] for dep, row in exact.items()})
        packages[pid] = produce_package(root, release, base, template, job, exact, tools) if job else template
    pinned_inputs(root, data['release_inputs'])
    artifact_plan = seal_plan({'kit_schema': 1, 'release': release, 'packages': list(packages.values())}, root)
    try:
        return publish_validated_plan(artifact_plan, output)
    except FileExistsError:
        require(not output.is_symlink() and read_json(output) == artifact_plan,
                'completed collection belongs to different production inputs')
        return dict(validate_plan(output, 'artifact'), reused_completed_collection=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('recipe', type=Path)
    parser.add_argument('collection', type=Path)
    parser.add_argument('--execute-local', action='store_true', help='invoke the pinned Unreal cook and Pak tools')
    args = parser.parse_args(argv)
    try:
        print(json.dumps(produce_collection(args.recipe, args.collection, args.execute_local), indent=2))
        return 0
    except (OSError, ValueError, TypeError, KeyError) as error:
        print(json.dumps({'status': 'PRODUCTION_REFUSED', 'error': str(error)}), file=sys.stderr)
        return 2


if __name__ == '__main__':
    raise SystemExit(main())
