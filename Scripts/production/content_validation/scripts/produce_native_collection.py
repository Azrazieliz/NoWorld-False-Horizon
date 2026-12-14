#!/usr/bin/env python3
"""Compile supported native definitions and feed their real receipts into the
existing independent Android collection cooker. Execution is explicitly opted in.
No C++ build, deployment, package signing or gameplay installation is performed.
"""
import argparse
import copy
import json
import math
import sys
from pathlib import Path

from compile_media_bindings import bind_media
from compile_definitions import produce, pinned_file, read
from import_native_assets import load_plan as load_import_plan, produce as import_assets
from native_collection_dependencies import resolve, resolve_import
from cook_package_collection import input_key, pinned_inputs, produce_collection
from seal_artifact_plan import publish_new_json
from validate import array, cid, digest, integer, obj, package_dependencies, require, safe_file, topo, validate_plan


def retain_json(value, path):
    require(not path.is_symlink(), 'A production evidence output cannot be a symlink: ' + str(path))
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        publish_new_json(value, path)
    except FileExistsError:
        require(not path.is_symlink() and read(path)[0] == value,
                'A retained production artifact has different source data: ' + str(path))
    return digest(path)


def add_pin(pins, name, value):
    require(name not in pins or pins[name] == value, 'Conflicting immutable production input: ' + name)
    pins[name] = value


def bind_edition_backgrounds(compilation, source_plan, imported):
    """An optional larger export is not a second, unrelated title.

    Resolve both standard and larger authoring claims to real local
    texture imports. A raw declaration cannot grant a new master identity.
    """
    selected = array(compilation.get('edition_backgrounds', []), 'edition backgrounds')
    require(all(cid(item) for item in selected) and len(set(selected)) == len(selected),
            'Edition backgrounds must name distinct stable definition IDs')
    pending = set(selected)
    actual = {row['asset']: row for row in imported.get('outputs', []) if row['kind'] == 'Texture2D'}
    for definition in source_plan['definitions']:
        if definition['system'] != 'native_presentation':
            continue
        key, fields = definition['definition_id'], definition['properties']
        if key not in pending and not any(field in fields for field in
                                          ('BackgroundMasterSha256', 'BackgroundMaxEdge', 'StandardEdition')):
            continue
        output = actual.get(fields.get('Background'))
        require(output and 'android_observation' in output and 'android' in output,
                'An edition background requires a measured native Android texture import in its owning package')
        evidence = output['android_observation']
        source = output['source']
        pinned_file(source['path'], source['sha256'])
        edge = evidence['max_edge']
        require(type(edge) is int and edge > 0 and edge <= max(evidence['width'], evidence['height']) and
                edge == output['android']['max_edge'] and evidence['stream_mips'] is True and
                evidence['cooked'] is False and evidence['device_measured'] is False,
                'Use an actual mip-streamed texture from the retained master, not a nominal upscale')
        for name, value in (('BackgroundMasterSha256', source['sha256']), ('BackgroundMaxEdge', edge)):
            require(name not in fields or (type(fields[name]) is type(value) and fields[name] == value),
                    'Authored edition identity conflicts with the observed source or measured Android profile')
            fields[name] = value
        pending.discard(key)
    require(not pending, 'An edition background was not found in its named native presentation definition')


def pin_into_project(pins, source, project):
    path = pinned_file(source['path'], source['sha256'])
    require(path.is_relative_to(project.parent), 'A compiled dependency must be hydrated in this exact source project')
    relative = path.relative_to(project.parent).as_posix()
    require(not any(part.is_symlink() for part in (project.parent / relative, *(project.parent / relative).parents)),
            'Native production inputs cannot use symlink aliases')
    add_pin(pins, relative, source['sha256'])


def operational_inputs(compilation, plan_file, stamp):
    """Validate all original files even when only inspecting job order."""
    jobs = []
    surfaces = {}
    seen = set()
    for pin in array(compilation.get('operational_exports', []), 'signed operational exports'):
        config_path = pinned_file(pin['path'], pin['sha256'])
        config, actual = read(config_path)
        require(actual == pin['sha256'] and actual not in seen,
                'Changed or duplicate operational invocation')
        seen.add(actual)
        require(config['native_source_plan'] == {'path': str(plan_file), 'sha256': stamp} and
                'output_plan' not in config and 'receipt' not in config,
                'Inline exports pin the owning original plan and use collection-managed outputs')
        for source in [config['native_library'], config['trusted_keys'], config['inputs'], config['source'],
                       *config.get('dependencies', [])]:
            pinned_file(source['path'], source['sha256'])
        if config['schema'] == 'noworld.operational-surface-production.v1':
            # A World definition has one OriginalSourceReference, even across archetypes.
            origin = (config['source']['sha256'], config['source']['revision'], config['operation'])
            owner, targets = surfaces.setdefault(config['definition_id'], (origin, set()))
            require(owner == origin and config['archetype'] not in targets,
                    'A surface cannot replace another export or change its owning definition source')
            targets.add(config['archetype'])
        else:
            require(config['schema'] == 'noworld.operational-morph-production.v1',
                    'Unsupported signed native export')
        jobs.append((config_path, actual))
    return jobs


def derive_operational_sources(jobs, template, directory):
    # Reinvoke the pure signed methods. Reuse an existing receipt only if this
    # actual invocation agrees, including its scope, operation and result.
    adapter = Path(__file__).resolve().parents[2] / 'asterion'
    if str(adapter) not in sys.path:
        sys.path.insert(0, str(adapter))
    from produce_native_surface import derive
    plan, evidence = template, []
    for index, (config, stamp) in enumerate(jobs):
        plan, receipt = derive(config, stamp, plan)
        path = directory / ('operational_export_%04d.json' % index)
        fingerprint = retain_json(receipt, path)
        plan['sources'].append({'path': str(path), 'sha256': fingerprint})
        evidence.append(path)
    return plan, evidence


def prepare_collection(recipe_path, resolved_path, execute=False):
    recipe_path = Path(recipe_path).resolve(strict=True)
    recipe, recipe_hash = read(recipe_path)
    root = recipe_path.parent
    resolved_path = Path(resolved_path).parent.resolve(strict=True) / Path(resolved_path).name
    require(resolved_path.parent == root and resolved_path != recipe_path and not resolved_path.is_symlink(),
            'Resolved recipe must have its own path beside the original source recipe')
    require(recipe.get('kit_schema') == 1, 'The existing NoWorld collection recipe is required')
    rows = array(recipe.get('packages'), 'packages')
    versions, dependencies, packages, plans, import_plans = {}, {}, {}, {}, {}
    roots = []
    exports = {}
    source_jobs, projected_evidence = {}, {}
    media = {}
    deferred_media = []
    retained = {}
    for item in rows:
        item = obj(item, 'package recipe')
        pid = item.get('package_id')
        require(cid(pid) and pid not in packages and integer(item.get('version')), 'Invalid or duplicate package revision')
        packages[pid] = item
        versions[pid] = item['version']
        if 'retained_plan' in item:
            path = safe_file(root, item['retained_plan'])
            require(path.parent == root, 'Retained collection plans must share the same exact evidence root')
            if path not in retained:
                _, validated = validate_plan(path, 'artifact', return_plan=True)
                retained[path] = {entry['package_id']: entry for entry in validated['packages']}
            previous = retained[path].get(pid)
            require(previous and previous['version'] == item['version'], 'Retained exact package revision unavailable')
            dependencies[pid] = package_dependencies(previous.get('dependencies', []), pid)
            if 'dependencies' in item:
                require(package_dependencies(item['dependencies'], pid) == dependencies[pid],
                        'Retained package dependency authority differs from its actual artifact receipt')
        else:
            dependencies[pid] = package_dependencies(item.get('dependencies', []), pid)
        compilation = item.get('definition_compilation')
        if compilation is None:
            require('asset_import' not in item, 'Native asset import must feed its owning native definition collection')
            continue
        require('retained_plan' not in item, 'A retained package cannot also request native source compilation')
        compilation = obj(compilation, 'definition compilation')
        plan_file = pinned_file(compilation['plan']['path'], compilation['plan']['sha256'])
        plan, stamp = read(plan_file)
        require(stamp == compilation['plan']['sha256'] and plan.get('package_id') == pid and
                plan.get('version') == item['version'] and plan.get('schema') == 'noworld.native-definitions/1',
                'Native definition template must name the exact owning package revision')
        project = Path(item['cook']['project']).resolve(strict=True)
        scope = plan['output_root']
        require(isinstance(scope, str) and item['cook']['roots'] == [scope],
                'A compiled collection owns exactly its declared source root; independent imported roots use separate jobs')
        folded_scope = scope.casefold()
        require(not any(previous_project == project and (folded_scope == previous or folded_scope.startswith(previous + '/') or
                    previous.startswith(folded_scope + '/')) for previous_project, previous in roots),
                'Compiled package roots overlap in their source project')
        roots.append((project, folded_scope))
        timeout = compilation.get('timeout_seconds')
        require(timeout is None or (type(timeout) in (int, float) and math.isfinite(timeout) and timeout > 0),
                'Native compilation timeout must be finite and positive')
        plans[pid] = (compilation, plan_file, plan, stamp, project)
        if 'operational_exports' in compilation:
            jobs = operational_inputs(compilation, plan_file, stamp)
            require(jobs, 'Signed native export stage has no invocation')
            exports[pid] = jobs
        if 'asset_import' in item:
            spec = obj(item['asset_import'], 'native asset import')
            import_file = pinned_file(spec['plan']['path'], spec['plan']['sha256'])
            import_plan, import_stamp = load_import_plan(import_file)
            require(import_plan['package_id'] == pid and import_plan['version'] == item['version'] and
                    import_plan['output_root'].startswith(scope + '/'),
                    'Imported native assets must occupy an isolated subtree of their exact owning collection')
            import_timeout = spec.get('timeout_seconds')
            require(import_timeout is None or (type(import_timeout) in (int, float) and
                    math.isfinite(import_timeout) and import_timeout > 0), 'Import timeout must be finite and positive')
            import_plans[pid] = (spec, import_file, import_plan, import_stamp)
        if 'asterion_inputs' in compilation:
            from asterion_collection_sources import original_provenance, read_inputs
            require(item.get('fixture') is False, 'A fixture cannot invoke retained source production')
            local = import_plans[pid][2] if pid in import_plans else None
            source_jobs[pid] = read_inputs(compilation['asterion_inputs'], plan, local)
            original_provenance(root, item, source_jobs[pid])
    order = topo(versions, {pid: [(edge['package_id'], edge['minimum_version']) for edge in edges]
                           for pid, edges in dependencies.items()}, 'package')
    closure = {}
    for pid in order:
        closure[pid] = set()
        for edge in dependencies[pid]:
            dep = edge['package_id']
            require('exact_version' not in edge or edge['exact_version'] == versions[dep], 'Exact dependency revision unavailable')
            closure[pid].add(dep)
            closure[pid].update(closure[dep])
        if pid in plans:
            compilation = plans[pid][0]
            needed = array(compilation.get('compile_dependencies', []), 'compile dependencies')
            require(len(needed) == len(set(needed)) and all(dep in closure[pid] and dep in plans for dep in needed),
                    'Compiled-source dependencies must be declared produced package dependencies')
            require(all(plans[dep][4] == plans[pid][4] for dep in needed),
                    'Automatic compiled-source reuse requires one exact source project; hydrate other source workspaces explicitly')
    if execute:
        # A local, explicit recipe is the only invocation authority. Reject
        # stale release, project and original evidence before native work.
        pinned_inputs(root, recipe['release_inputs'])
        editor = obj(recipe['tools']['editor'], 'pinned editor')
        pinned_file(editor['path'], editor['sha256'])
        for pid in source_jobs:
            compilation, _, plan, _, project = plans[pid]
            row = packages[pid]
            pinned_inputs(project.parent, row['cook']['cook_inputs'])
            pinned_inputs(root, row['evidence_inputs'])
            for pin in plan['sources']:
                pinned_file(pin['path'], pin['sha256'])
            for key in ('module_manifest', 'module'):
                pinned_file(compilation[key]['path'], compilation[key]['sha256'])

    for pid in order:
        if pid not in plans:
            continue
        compilation, _, plan, _, project = plans[pid]
        if pid in source_jobs and execute:
            from asterion_collection_sources import project as project_retained
            prior = import_plans.get(pid)
            imported, evidence, directory = project_retained(
                compilation['asterion_inputs'], source_jobs[pid], plan,
                copy.deepcopy(prior[2]) if prior else None, root, packages[pid], recipe['release'], retain_json)
            projected_evidence[pid] = evidence
            if imported is not None and (not prior or imported != prior[2]):
                if prior:
                    original = {'path': str(prior[1]), 'sha256': prior[3]}
                    if original not in plan['sources']:
                        plan['sources'].append(original)
                derived = directory / ('assets_' + input_key(imported) + '.json')
                import_stamp = retain_json(imported, derived)
                resolved_import, observed = load_import_plan(derived)
                require(observed == import_stamp and resolved_import == imported, 'Retained import plan changed')
                spec = copy.deepcopy(prior[0]) if prior else {'order_by_dependencies': True}
                spec['plan'] = {'path': str(derived), 'sha256': observed}
                packages[pid]['asset_import'] = spec
                import_plans[pid] = (spec, derived, resolved_import, observed)
                evidence.append(derived)
        if 'media_bindings' in compilation:
            if not execute and (pid in source_jobs or closure[pid].intersection(source_jobs)):
                spec = compilation['media_bindings']
                pinned_file(spec['path'], spec['sha256'])
                deferred_media.append(pid)
            else:
                # Resolve after the complete package graph, not in incidental
                # recipe order. A shared recording stays in its owning library.
                shared = {dep: import_plans[dep][2] for dep in closure[pid]
                          if dep in import_plans and plans[dep][4] == plans[pid][4]}
                local = import_plans[pid][2] if pid in import_plans else None
                media[pid] = bind_media(plans[pid][2], local, compilation['media_bindings'], shared)
    required, providers, ordering = resolve(order, plans, import_plans, closure)
    if not execute:
        return {'status': 'NATIVE_COLLECTION_PLAN_ONLY', 'dependency_order': order,
                'source_dependencies': required,
                'asset_order': {pid: [import_plans[pid][2]['assets'][i]['relative_path'] for i in indices]
                                for pid, indices in ordering.items()},
                'compiled_packages': [pid for pid in order if pid in plans],
                'media_bindings': {pid: len(media[pid]) for pid in order if pid in media},
                'deferred_media': deferred_media,
                'pending_retained_invocations': {pid: len(source_jobs[pid][1]) for pid in order if pid in source_jobs},
                'operational_exports': {pid: len(exports[pid]) for pid in order if pid in exports},
                'imported_packages': [pid for pid in order if pid in import_plans], 'native_execution': False}

    # The source recipe, release inputs and original evidence stay immutable.
    pinned_inputs(root, recipe['release_inputs'])
    resolved = copy.deepcopy(recipe)
    resolved_rows = {row['package_id']: row for row in resolved['packages']}
    produced = {}
    for pid in order:
        if pid not in plans:
            continue
        compilation, template_file, template, template_hash, project = plans[pid]
        item = resolved_rows[pid]
        source_inputs = dict(item['cook']['cook_inputs'])
        pinned_inputs(project.parent, source_inputs)
        original_evidence = dict(item['evidence_inputs'])
        pinned_inputs(root, original_evidence)
        require(all(item[field] in original_evidence for field in ('manifest', 'provenance')),
                'The owning source manifest and actual provenance must be exact initial evidence inputs')
        require(project.name in source_inputs, 'The exact project file is a required compilation/cook input')
        source_plan = copy.deepcopy(template)
        require(isinstance(source_plan.get('sources'), list) and source_plan['sources'],
                'Original native inputs must be explicitly pinned before derived production plans')
        for source in source_plan['sources']:
            pinned_file(source['path'], source['sha256'])
        source_pins = {str(Path(row['path']).resolve()): row['sha256'] for row in source_plan['sources']}
        require(len(source_pins) == len(source_plan['sources']), 'Duplicate original native source input')
        add_pin(source_pins, str(template_file), template_hash)
        dependency_receipts = {}
        for dependency in required[pid]:
            evidence_path, evidence = produced[dependency]
            dependency_receipts[dependency] = digest(evidence_path)
            for source in evidence['source_package_inputs'] + evidence['source_native_sidecar_inputs']:
                pin_into_project(source_inputs, source, project)
                add_pin(source_pins, str(Path(source['path']).resolve()), source['sha256'])
        key_inputs = {'package': pid, 'version': item['version'], 'template_sha256': template_hash,
                         'project': str(project), 'inputs': source_inputs, 'dependencies': dependency_receipts,
                         'compiler': compilation, 'editor': editor, 'asset_import': item.get('asset_import')}
        if pid in projected_evidence:
            key_inputs['retained_sources'] = {path.relative_to(root).as_posix(): digest(path)
                                              for path in projected_evidence[pid]}
            key_inputs['retained_inputs'] = dict(source_pins)
        if pid in exports:
            adapter = Path(__file__).resolve().parents[2] / 'asterion'
            key_inputs['operational_tools'] = {name: digest(adapter / name) for name in
                                              ('produce_native_surface.py', 'native_morph_curves.py')}
        if pid in media:
            media_tool = Path(__file__).resolve().with_name('compile_media_bindings.py')
            key_inputs['media_adapter'] = digest(media_tool)
        resolve_assets = pid in import_plans and (providers[pid] or
            ordering[pid] != list(range(len(import_plans[pid][2]['assets']))))
        if resolve_assets or required[pid]:
            resolver = Path(__file__).resolve().with_name('native_collection_dependencies.py')
            key_inputs['asset_resolver'] = digest(resolver)
            add_pin(source_pins, str(resolver), key_inputs['asset_resolver'])
            key_inputs['source_owners'] = required[pid]
        key = input_key(key_inputs)
        directory = root / 'compiled_collections' / key
        require(directory.resolve().is_relative_to(root) and not directory.is_symlink() and
                not directory.parent.is_symlink(), 'Native production output escaped its evidence root')
        directory.mkdir(parents=True, exist_ok=True)
        manifest = compilation['module_manifest']
        module = compilation['module']
        for spec in (manifest, module):
            pin_into_project(source_inputs, spec, project)
        import_evidence = list(projected_evidence.get(pid, []))
        if pid in exports:
            source_plan, export_evidence = derive_operational_sources(exports[pid], source_plan, directory)
            for original in source_plan['sources']:
                path = pinned_file(original['path'], original['sha256'])
                add_pin(source_pins, str(path), original['sha256'])
            for name, fingerprint in key_inputs['operational_tools'].items():
                add_pin(source_pins, str(pinned_file(adapter / name, fingerprint)), fingerprint)
            import_evidence.extend(export_evidence)
        if pid in media:
            media_receipt = directory / 'media_bindings.json'
            media_stamp = retain_json({'schema': 'noworld.native-media-mapping/1',
                                       'source': compilation['media_bindings'], 'bindings': media[pid]}, media_receipt)
            add_pin(source_pins, str(media_receipt), media_stamp)
            add_pin(source_pins, str(media_tool), key_inputs['media_adapter'])
            import_evidence.append(media_receipt)
        imported = {}
        if pid in import_plans:
            spec, import_file, import_plan, import_stamp = import_plans[pid]
            require(digest(import_file) == import_stamp == spec['plan']['sha256'], 'Original import template changed')
            if resolve_assets:
                add_pin(source_pins, str(import_file), import_stamp)
                import_plan = resolve_import(import_plan, ordering[pid], providers[pid], produced)
                import_file = directory / 'resolved_asset_import.json'
                import_stamp = retain_json(import_plan, import_file)
                import_evidence.append(import_file)
            import_receipt = directory / 'asset_import_receipt.json'
            imported = import_assets(editor['path'], editor['sha256'], project, source_inputs[project.name],
                                     manifest['path'], manifest['sha256'], module['path'], module['sha256'],
                                     import_file, import_receipt, spec.get('timeout_seconds'))
            for source in imported['source_package_inputs'] + imported['source_native_sidecar_inputs']:
                pin_into_project(source_inputs, source, project)
                add_pin(source_pins, source['path'], source['sha256'])
            for source in import_plan['sources']:
                add_pin(source_pins, source['path'], source['sha256'])
                path = Path(source['path'])
                if path.is_relative_to(project.parent) and path.suffix in ('.uasset', '.umap', '.uexp', '.ubulk', '.uptnl'):
                    pin_into_project(source_inputs, source, project)
            add_pin(source_pins, str(import_file), import_stamp)
            add_pin(source_pins, str(import_receipt), digest(import_receipt))
            provenance = directory / 'asset_import_source.json'
            retain_json({'path': str(import_file), 'sha256': import_stamp, 'sources': import_plan['sources']}, provenance)
            import_evidence += [import_receipt, import_receipt.with_suffix(import_receipt.suffix + '.command.json'), provenance]
            item.pop('asset_import')
        bind_edition_backgrounds(compilation, source_plan, imported)
        source_plan['sources'] = [{'path': path, 'sha256': stamp} for path, stamp in sorted(source_pins.items())]
        compiled_plan = directory / 'resolved_native_plan.json'
        retain_json(source_plan, compiled_plan)
        receipt = directory / 'native_receipt.json'
        data = produce(editor['path'], editor['sha256'], project, source_inputs[project.name],
                       manifest['path'], manifest['sha256'], module['path'], module['sha256'],
                       compiled_plan, receipt, compilation.get('timeout_seconds'))
        produced[pid] = (receipt, data)
        pinned_inputs(root, original_evidence)
        for source in data['source_package_inputs'] + data['source_native_sidecar_inputs']:
            pin_into_project(source_inputs, source, project)
        declared = read(safe_file(root, item['manifest']))[0]
        require(declared.get('definition_bundles') == [data['bundle_asset']],
                'The owning source manifest must declare the exact produced bundle; other bundles use independent jobs')
        descriptors = directory / 'definitions.json'
        graph = directory / 'asset_graph.json'
        imports = directory / 'imports_outside_game.json'
        editor_only = directory / 'editor_only_imports.json'
        retain_json(data['definition_descriptors'], descriptors)
        retain_json(data['source_asset_graph'], graph)
        retain_json(data['source_imports_outside_game'], imports)
        retain_json(data['source_editor_only_imports'], editor_only)
        evidence_inputs = original_evidence
        for field, path in (('definitions', descriptors), ('asset_graph', graph)):
            item[field] = path.relative_to(root).as_posix()
            add_pin(evidence_inputs, item[field], digest(path))
        for path in (receipt, compiled_plan, imports, editor_only, *import_evidence):
            add_pin(evidence_inputs, path.relative_to(root).as_posix(), digest(path))
        item['cook']['cook_inputs'] = source_inputs
        item['evidence_inputs'] = evidence_inputs
        item.pop('definition_compilation')
        require(digest(template_file) == template_hash, 'Original native template changed during compilation')
    require(digest(recipe_path) == recipe_hash, 'Original collection recipe changed during production')
    pinned_inputs(root, recipe['release_inputs'])
    resolved['native_compilation_source'] = {'path': recipe_path.name, 'sha256': recipe_hash,
        'receipts': {pid: {'path': path.relative_to(root).as_posix(), 'sha256': digest(path)}
                     for pid, (path, _) in produced.items()}}
    retain_json(resolved, resolved_path)
    return {'status': 'NATIVE_COLLECTION_SOURCES_PRODUCED', 'resolved_recipe': str(resolved_path),
            'dependency_order': order, 'compiled_packages': list(produced), 'cooked': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('recipe', type=Path)
    parser.add_argument('resolved_recipe', type=Path)
    parser.add_argument('collection', type=Path)
    parser.add_argument('--execute-local', action='store_true')
    args = parser.parse_args()
    try:
        require(len({args.recipe.resolve(), args.resolved_recipe.resolve(), args.collection.resolve()}) == 3,
                'The source recipe, resolved recipe and final collection require distinct paths')
        result = prepare_collection(args.recipe, args.resolved_recipe, args.execute_local)
        if args.execute_local:
            result = produce_collection(args.resolved_recipe, args.collection, True)
        print(json.dumps(result, indent=2))
        return 0
    except (OSError, ValueError, TypeError, KeyError) as error:
        print(json.dumps({'status': 'NATIVE_COLLECTION_REFUSED', 'error': str(error)}), file=sys.stderr)
        return 2


if __name__ == '__main__':
    raise SystemExit(main())
