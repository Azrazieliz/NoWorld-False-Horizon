"""Materialize retained WP09 output into the existing NoWorld production plans.

This module runs only in an explicitly authorized production workspace. A
downloaded manifest, intake JSON or unverified exported folder cannot invoke
the host or supply an installer grant. There are no synthetic source defaults.
"""
import copy
import hashlib
import os
from pathlib import Path
import re
import sys
import tempfile

from compile_definitions import digest, pinned_file, read
from validate import array, cid, integer, obj, require, safe_file, sha, validate_asterion
from native_collection_dependencies import object_name
import native_source_conversion as conversion
import native_glb_motion as motion

ROOT = Path(__file__).resolve().parents[4]
SCRIPTS = ROOT / 'Scripts'
PRODUCTION = SCRIPTS / 'production'
for directory in (SCRIPTS, PRODUCTION):
    if str(directory) not in sys.path:
        sys.path.insert(0, str(directory))
import asterion_content_intake as intake
import prepare_asterion_native as runtime


def exact_pin(pin):
    path = pinned_file(pin['path'], pin['sha256'])
    require(str(path) == pin['path'], 'Production requires the exact absolute source path without aliases')
    return path


def source_json(pin):
    value, stamp = read(exact_pin(pin))
    require(stamp == pin['sha256'], 'Production source changed while reading')
    return obj(value, 'production source')


def retained_key(row):
    fields = ('namespace', 'revision', 'id', 'type')
    require(set(row) == set(fields) and all(isinstance(row[k], str) and row[k].strip() and
            '\0' not in row[k] for k in fields), 'An exact typed Asterion record identity is required')
    return tuple(row[k] for k in fields)


def read_inputs(spec, plan, imports):
    sheet = source_json(spec)
    require(set(sheet) <= {'schema', 'package_id', 'version', 'native_library', 'trusted_keys', 'jobs', 'asset_root'}
            and sheet['schema'] == 'noworld.asterion.native-inputs/1' and
            sheet['package_id'] == plan['package_id'] and integer(sheet['version']) and
            sheet['version'] == plan['version'], 'Asterion inputs must belong to this exact production package')
    binary = sheet['native_library']
    require(binary['source_commit'] == runtime.REVISION and
            exact_pin(binary) == runtime.binary_paths(ROOT, 'Win64')[0].resolve(),
            'Only the installed production host at the approved Asterion gitlink is supported')
    require(source_json(sheet['trusted_keys']), 'Explicit public Asterion trust roots required')
    seen = set()
    jobs = []
    for job in array(sheet['jobs'], 'retained production jobs'):
        require(set(job) == {'intake', 'bindings'} and job['intake']['sha256'] not in seen,
                'Each invocation must have one explicit set of consumers')
        request = source_json(job['intake'])
        require(request.get('schema') == intake.SCHEMA, 'Expected a genuine Asterion intake request')
        pins = [request['source'], *request.get('dependencies', [])]
        selected = {intake.key(pin) for pin in pins}
        require(len(selected) == len(pins), 'Duplicate source namespace/revision')
        for pin in pins:
            exact_pin(pin)
        bindings = array(job['bindings'], 'native consumers')
        require(bindings, 'A retained invocation cannot end at an unused receipt')
        for binding in bindings:
            require(set(binding) == {'object', 'target'}, 'Bind an exact object and one native target')
            key = retained_key(binding['object'])
            require(key[:2] in selected, 'Consumer references an unpinned source revision')
            target = obj(binding['target'], 'native target')
            kind = target['kind']
            require(kind in ('asset', 'morphs', 'properties', 'definitions', 'catalog') and
                    (kind in ('asset', 'morphs')) == (key[3] == 'native:resource'),
                    'An exported resource and a semantic record have distinct native consumers')
            if kind == 'asset':
                if 'conversion' in target:
                    options = obj(target['conversion'], 'explicit native conversion')
                    if 'tool' in options:
                        exact_pin(options['tool'])
                root = sheet.get('asset_root')
                require(isinstance(root, str) and root.startswith(plan['output_root'] + '/') and
                        re.fullmatch(r'/Game/NoWorld/Packages/[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)+', root) and
                        (not imports or root == imports['output_root']),
                        'Retained assets must use the exact owning import subtree')
            elif kind in ('properties', 'definitions'):
                require(re.fullmatch(r'/Script/OfflineGame\.[A-Za-z0-9_]+', target['native_class']),
                        'A production projection cannot introduce a new native class')
        seen.add(job['intake']['sha256'])
        jobs.append((job, request))
    require(jobs, 'Empty Asterion projection')
    return sheet, jobs


def original_provenance(root, package, prepared):
    """Tie each selected producer to real, already retained originals. The
    adapter may add mappings, never invent a derivative type, ID or rights."""
    filename = package['provenance']
    path = safe_file(root, filename)
    original = {'path': str(path), 'sha256': package['evidence_inputs'][filename]}
    provenance = source_json(original)
    require(provenance.get('spec_sha256') == '42c47ae74ee097d78acc11ea1df98fc6637c768477fa0d8eccc6cf2e06e742b8'
            and provenance.get('adapter_version'), 'The original Asterion controlling contract is required')
    source_ids = {}
    for _, request in prepared[1]:
        for pin in [request['source'], *request.get('dependencies', [])]:
            key = intake.key(pin)
            matches = [row for row in array(provenance['sources'], 'original source ledger')
                       if row.get('revision') == pin['revision'] and row.get('sha256') == pin['sha256']
                       and row.get('namespace', key[0]) == key[0]]
            require(len(matches) == 1 and cid(matches[0]['source_id']) and matches[0].get('fixture') is False and
                    digest(safe_file(root, matches[0]['file'])) == pin['sha256'],
                    'Every retained output needs an exact original non-fixture provenance source')
            value = (matches[0]['source_id'], pin['sha256'])
            require(source_ids.setdefault(key, value) == value, 'Conflicting Asterion source identity across jobs')
    return original, provenance, source_ids


def selected_value(payload, path):
    path = array(path, 'semantic source path')
    require(path and path[0] not in ('consumption', 'outputRights'),
            'Export authorization is not executable content')
    value = payload
    for part in path:
        if isinstance(value, dict):
            require(isinstance(part, str) and part in value, 'Missing exact semantic field')
        else:
            require(isinstance(value, list) and type(part) is int and 0 <= part < len(value),
                    'Missing exact semantic row')
        value = value[part]
    return copy.deepcopy(value)


def project_semantic(plan, target, payload):
    """Only import exact native properties. No prompt, guessed family name,
    generated ID, or arbitrary expression is accepted as a conversion.
    """
    system = target['system']
    require(isinstance(system, str) and re.fullmatch(r'[A-Za-z0-9_]+', system),
            'An existing native system is required')
    if target['kind'] == 'catalog':
        require(set(target) == {'kind', 'system', 'source'}, 'Invalid catalog binding')
        value = obj(selected_value(payload, target['source']), 'exported catalog')
        require(value, 'An empty object cannot stand in for a catalog')
        plan.setdefault('catalogs', []).append({'system': system, 'json': intake.encode(value).decode('utf-8')})
        return len(value)
    if target['kind'] == 'definitions':
        require(set(target) == {'kind', 'system', 'native_class', 'source'}, 'Invalid definition binding')
        rows = selected_value(payload, target['source'])
        rows = rows if isinstance(rows, list) else [rows]
        require(rows, 'No native definitions in the selected original')
        for row in rows:
            require(isinstance(row, dict) and set(row) <= {'asset_name', 'definition_id', 'version', 'properties',
                    'dependencies', 'measure_appearance'} and cid(row['definition_id']) and integer(row['version']) and
                    re.fullmatch(r'[A-Za-z0-9_]+', row['asset_name']) and obj(row['properties'], 'native properties'),
                    'An exported definition needs its original ID, revision, native asset name and real properties')
            require(not any((item['system'].casefold(), item['definition_id'].casefold()) ==
                            (system.casefold(), row['definition_id'].casefold()) for item in plan['definitions']),
                    'An exported definition cannot shadow a retained identity')
            plan['definitions'].append({**row, 'system': system, 'native_class': target['native_class']})
        return len(rows)
    require(target['kind'] == 'properties' and set(target) ==
            {'kind', 'system', 'native_class', 'definition_id', 'fields'}, 'Invalid native property binding')
    selected = [item for item in plan['definitions'] if
                all(item[key] == target[key] for key in ('system', 'native_class', 'definition_id'))]
    require(len(selected) == 1, 'Retained semantic fields must identify one exact existing definition')
    props = selected[0]['properties']
    fields = obj(target['fields'], 'property paths')
    require(fields, 'No native properties were selected')
    for name, binding in fields.items():
        require(re.fullmatch(r'[A-Za-z0-9_]+', name) and not any(k.casefold() == name.casefold() for k in props),
                'A projected native property cannot replace an authored value')
        require(set(binding) == {'source', 'encoding'} and binding['encoding'] in ('native', 'decimal64'),
                'An explicit native value or lossless 64-bit conversion is required')
        value = selected_value(payload, binding['source'])
        if binding['encoding'] == 'decimal64':
            require(type(value) is int and -(1 << 63) <= value < (1 << 64), 'Not a lossless native integer')
            value = str(value)  # Signedness and exact bounds are checked by the actual reflected property.
        props[name] = value
    return len(fields)


def retain_file(source, destination, expected):
    require(not destination.is_symlink() and digest(source) == expected, 'Retained asset bytes changed')
    if not destination.exists():
        try:
            os.link(source, destination)  # same private volume; no overwrite of a concurrent result
        except FileExistsError:
            pass
    require(destination.is_file() and not destination.is_symlink() and digest(destination) == expected,
            'A conflicting retained file already occupies the destination')
    return {'path': str(destination), 'sha256': expected}


def bind_asset(entry, target, exported, directory, scope, retain_json):
    kind = target['asset_class']
    require(set(target) <= {'kind', 'asset_class', 'relative_path', 'settings', 'definition_id', 'bind',
                            'conversion', 'android'} and
            cid(target['definition_id']) and
            re.fullmatch(r'[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)*', target['relative_path']) and
            isinstance(target['settings'], dict), 'The native import needs an exact path and authored options')
    asset = {'relative_path': target['relative_path'], 'kind': kind, 'settings': target['settings']}
    if 'android' in target:
        asset['android'] = obj(target['android'], 'native mobile delivery policy')
    if 'conversion' in target:
        pin, proof, observed = conversion.derive(entry, target, exported, directory, scope, retain_json)
        return ({**asset, 'source': pin, 'conversion': proof}, observed)
    suffix = {('Texture2D', 'image/png'): '.png', ('Texture2D', 'image/jpeg'): '.jpg',
              ('SoundWave', 'audio/wav'): '.wav', ('SoundWave', 'audio/x-wav'): '.wav',
              ('MaterialInstanceConstant', 'application/json'): '.json',
              ('StaticMesh', 'model/fbx'): '.fbx', ('SkeletalMesh', 'model/fbx'): '.fbx',
              ('AnimSequence', 'model/fbx'): '.fbx'}.get((kind, entry['mime']))
    require(suffix is not None, 'This actual artifact requires a separate source conversion: ' + entry['mime'])
    path = directory / (entry['sha256'] + suffix)
    pin = retain_file(exported, path, entry['sha256'])
    if suffix == '.json':
        require(source_json(pin).get('schema') == 'noworld.material-instance/1',
                'The retained material must be an actual native material-instance description')
    return {**asset, 'source': pin}, {}


def connect_asset(plan, target, asset):
    """Resolve an authored native slot, including existing wardrobe parts,
    motion entries or presentation cues. Never create an imaginary consumer."""
    for link in array(target['bind'], 'asset consumers'):
        require(set(link) == {'system', 'native_class', 'path'} and link['path'],
                'Each consumer must select a native definition and property path')
        rows = [row for row in plan['definitions'] if row['definition_id'] == target['definition_id'] and
                row['system'] == link['system'] and row['native_class'] == link['native_class']]
        require(len(rows) == 1, 'A generated asset must bind to one exact native definition')
        value = rows[0]['properties']
        path = array(link['path'], 'native destination path')
        for key in path[:-1]:
            require((isinstance(value, dict) and isinstance(key, str) and key in value) or
                    (isinstance(value, list) and type(key) is int and 0 <= key < len(value)),
                    'Asset binding cannot invent a missing destination row')
            value = value[key]
        name = path[-1]
        require(isinstance(value, dict) and isinstance(name, str) and name and '\0' not in name and
                not any(key.casefold() == name.casefold() for key in value),
                'An asset binding needs one unoccupied native property or slot')
        value[name] = asset


def project(spec, prepared, plan, imports, root, package, release, retain_json):
    """Repeat the real authorized native operation, never deserialize an
    intake receipt as authority. Retain the exact readbacks and source links.
    """
    sheet, jobs = prepared
    original, provenance, producers = original_provenance(root, package, prepared)
    links = array(provenance.setdefault('mappings', []), 'retained source mappings')
    require(source_json(spec) == sheet, 'The signed-source projection changed after planning')
    sdk = runtime.require_clean_pin(ROOT)
    native, receipt = runtime.binary_paths(ROOT, 'Win64')
    require(runtime.read_receipt(ROOT, 'Win64') == sheet['native_library']['sha256'],
            'The game-side Asterion build receipt and selected native library must agree')
    runtime.inspect_win64_abi(native)
    sys.path.insert(0, str(sdk))
    before = sys.dont_write_bytecode
    try:
        sys.dont_write_bytecode = True
        import asterion.native_host as host
    finally:
        sys.dont_write_bytecode = before
    require(Path(host.__file__).resolve().is_relative_to(sdk.resolve()),
            'The native production adapter must come from the approved clean SDK checkout')
    library = host.NativeLibrary(native)
    trusted = source_json(sheet['trusted_keys'])
    source_pins = {}
    evidence = []

    def pin(row):
        path = str(exact_pin(row))
        require(source_pins.setdefault(path, row['sha256']) == row['sha256'], 'Conflicting source revision')

    for row in [*plan['sources'], original, spec, sheet['native_library'], sheet['trusted_keys']]:
        pin(row)
    for tool in (Path(__file__).resolve(), Path(intake.__file__).resolve(), Path(runtime.__file__).resolve(),
                 Path(conversion.__file__).resolve(), Path(motion.__file__).resolve(),
                 PRODUCTION / 'character_package_import.py', receipt):
        pin({'path': str(tool), 'sha256': digest(tool)})
    for job, request in jobs:
        pin(job['intake'])
        for binding in job['bindings']:
            options = binding['target'].get('conversion', {})
            if 'tool' in options:
                pin(options['tool'])
            if options.get('adapter') == 'glb.fbx/1':
                pin({'path': str(motion.RUNNER), 'sha256': digest(motion.RUNNER)})
        for row in [request['source'], *request.get('dependencies', [])]:
            pin(row)

    def verify():
        for path, stamp in source_pins.items():
            pinned_file(path, stamp)
        require(runtime.read_receipt(ROOT, 'Win64') == sheet['native_library']['sha256'],
                'The production runtime changed during intake')

    destination = root / 'compiled_asterion' / spec['sha256'][:24]
    require(destination.resolve() == destination, 'Asterion evidence cannot use a symlink alias')
    destination.mkdir(parents=True, exist_ok=True)
    identity = {'source_commit': runtime.REVISION, 'source_tree': runtime.TREE, 'abi': runtime.ABI,
                'native_library_sha256': sheet['native_library']['sha256'],
                'trust_file_sha256': sheet['trusted_keys']['sha256'], 'host_receipt_sha256': digest(receipt)}
    routes, pending, texture_bindings, motion_routes = [], [], [], []
    for job, request in jobs:
        require(source_json(job['intake']) == request, 'The exact invocation changed before production')
        with tempfile.TemporaryDirectory(prefix='.invocation-', dir=destination) as folder:
            scratch = Path(folder) / 'retained'
            result = intake.stage(request, library, trusted, scratch, runtime_identity=identity, verify_runtime=verify)
            manifest = scratch / 'receipt.json'
            stamp = digest(manifest)
            require(intake.read_json(manifest, expected_sha256=stamp) == result and
                    result['published'] is False and result['runtime_identity'] == identity,
                    'The retained invocation record changed before materialization')
            directory = destination / stamp[:24]
            require(directory.resolve() == directory, 'Retained output path is not a plain evidence directory')
            directory.mkdir(exist_ok=True)
            actual = {(row['namespace'], row['revision'], row['record']['id'], row['record']['type']): row['record']
                      for row in result['semantic_records']}
            resources = {}
            for entry in result['artifacts']:
                resource = entry['namespace'], entry['revision'], entry['resource'], 'native:resource'
                name = entry['file']
                require(resource in actual and resource not in resources and Path(name).name == name and
                        sha(entry['sha256']) and (scratch / name).stat().st_size == entry['size'],
                        'Retained resource lost its exact semantic record or bytes')
                source = retain_file(scratch / name, directory / name, entry['sha256'])
                pin(source)
                resources[resource] = (entry, Path(source['path']))
            for binding in job['bindings']:
                key = retained_key(binding['object'])
                require(key in actual, 'A requested native record is absent from the actual output')
                target = binding['target']
                outputs = []
                lineage = {}
                motion_route = None
                if target['kind'] == 'morphs':
                    require(key in resources and resources[key][0]['mime'] == 'model/gltf-binary',
                            'A facial motion binding requires the retained original GLB')
                    entry, source = resources[key]
                    observed = motion.facial(source, target)
                    lineage = {'original': {k: entry[k] for k in ('sha256', 'size', 'mime', 'resource')},
                               'tracks_sha256': conversion.fingerprint(observed)}
                    motion_route = (target['motion_id'], observed, None)
                    count = len(observed['morph_tracks'])
                elif target['kind'] == 'asset':
                    require(key in resources, 'An object description cannot substitute for exported bytes')
                    if imports is None:
                        imports = {'schema': 'noworld.native-asset-import/1', 'package_id': plan['package_id'],
                                   'version': plan['version'], 'output_root': sheet['asset_root'],
                                   'sources': [], 'assets': []}
                    entry, source = resources[key]
                    asset, observed = bind_asset(entry, target, source, directory, imports['output_root'], retain_json)
                    import_pins = [asset['source']]
                    if 'conversion' in asset:
                        proof = asset['conversion']
                        import_pins.extend({'path': item['path'], 'sha256': item['sha256']}
                                           for item in (proof['original'], proof))
                        if Path(proof['path']) not in evidence:
                            evidence.append(Path(proof['path']))
                        lineage = {'conversion_sha256': proof['sha256'], 'original': proof['original']}
                        if observed.get('required_textures'):
                            texture_bindings.append(observed['required_textures'])
                    for item in import_pins:
                        pin(item)
                        if item not in imports['sources']:
                            imports['sources'].append(item)
                    imports['assets'].append(asset)
                    outputs.append((target['definition_id'], object_name(imports['output_root'], asset['relative_path'])))
                    if asset['kind'] == 'AnimSequence' and 'conversion' in asset:
                        motion_route = (target['conversion']['motion_id'], observed['selected'], outputs[0][1])
                    if 'bind' in target:
                        require(target['bind'], 'No native asset consumers selected')
                        pending.append((target, outputs[0][1]))
                    count = 1
                else:
                    count = project_semantic(plan, target, actual[key]['payload'])
                    if target['kind'] == 'catalog':
                        outputs.append((plan['bundle_id'], object_name(plan['output_root'], plan['bundle_name'])))
                    else:
                        added = (plan['definitions'][-count:] if target['kind'] == 'definitions' else
                                 [row for row in plan['definitions'] if row['system'] == target['system'] and
                                  row['definition_id'] == target['definition_id']])
                        outputs.extend((row['definition_id'], object_name(plan['output_root'], row['asset_name']))
                                       for row in added)
                for definition, native_path in outputs:
                    link = {'source_id': producers[key[:2]][0], 'definition_id': definition, 'native_asset': native_path}
                    if link not in links:
                        links.append(link)
                routes.append({'invocation_sha256': stamp, 'source': binding['object'], **lineage,
                               'target': target, 'count': count, 'outputs': [list(pair) for pair in outputs]})
                if motion_route is not None:
                    motion_routes.append((routes[-1], producers[key[:2]][0], motion_route))
            evidence.append(directory / 'receipt.json')
            pin(retain_file(manifest, evidence[-1], stamp))
            intake.sync_directory(directory)
    for target, asset in pending:
        connect_asset(plan, target, asset)
    for route, producer, (motion_id, observed, native_path) in motion_routes:
        identity = route['target']['definition_id']
        route['facial_channels'] = motion.bind_tracks(plan, identity, motion_id, observed, native_path)
        library = next(row for row in plan['definitions'] if row['definition_id'] == identity and
                       row['system'] == 'motion' and row['native_class'] == '/Script/OfflineGame.OGSharedMotionLibrary')
        asset = object_name(plan['output_root'], library['asset_name'])
        route['outputs'].append([identity, asset])
        link = {'source_id': producer, 'definition_id': identity, 'native_asset': asset}
        if link not in links:
            links.append(link)
    conversion.validate_texture_bindings(imports, texture_bindings)
    mapping = {'schema': 'noworld.asterion.native-projection/1', 'package_id': plan['package_id'],
               'version': plan['version'], 'binding': spec, 'consumers': routes, 'published': False,
               'runtime_verified': False, 'installer_grant': False}
    fingerprint = hashlib.sha256(intake.encode(mapping)).hexdigest()
    proof = destination / (fingerprint + '.json')
    pin({'path': str(proof), 'sha256': retain_json(mapping, proof)})
    evidence.append(proof)
    require('native_projection' not in provenance, 'A prior projection cannot be replaced in place')
    provenance['native_projection'] = {'path': proof.relative_to(root).as_posix(), 'sha256': digest(proof),
                                       'original_sha256': original['sha256']}
    validate_asterion(provenance, root, release, 'artifact')
    metadata = destination / ('sources_' + hashlib.sha256(intake.encode(provenance)).hexdigest() + '.json')
    pin({'path': str(metadata), 'sha256': retain_json(provenance, metadata)})
    evidence.append(metadata)
    package['provenance'] = metadata.relative_to(root).as_posix()
    package['evidence_inputs'][package['provenance']] = digest(metadata)
    verify()
    runtime.require_clean_pin(ROOT)
    plan['sources'] = [{'path': path, 'sha256': stamp} for path, stamp in sorted(source_pins.items())]
    return imports, evidence, destination
