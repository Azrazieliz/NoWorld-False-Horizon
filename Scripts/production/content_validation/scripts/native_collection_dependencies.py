"""Resolve import-time dependencies only from original asset bindings and package authority."""
from pathlib import Path

from compile_definitions import read
from validate import require, topo
from import_native_assets import declared_outputs


def references(row):
    settings = row['settings']
    kind = row['kind']
    if kind == 'MaterialInstanceConstant':
        material, stamp = read(Path(row['source']['path']))
        require(stamp == row['source']['sha256'] and material['schema'] == 'noworld.material-instance/1',
                'The original material source changed')
        yield material['parent']
        yield from material['textures'].values()
    if kind in ('StaticMesh', 'SkeletalMesh'):
        yield from settings['material_slots']
    if kind == 'SkeletalMesh':
        if 'existing' in settings['skeleton']:
            yield settings['skeleton']['existing']
        if settings['physics_asset']:
            yield settings['physics_asset']
    if kind == 'AnimSequence':
        yield settings['skeleton']


def rig_references(plan):
    for definition in plan['definitions']:
        properties = definition['properties']
        if definition['native_class'] == '/Script/OfflineGame.OGCharacterAppearanceDefinition':
            for wardrobe in properties['Wardrobes']:
                for part in wardrobe['Parts']:
                    yield part['Mesh']
                    if part.get('NativeSkeleton'):
                        yield part['NativeSkeleton']
                    if part.get('PhysicsAsset'):
                        yield part['PhysicsAsset']
                    yield from part.get('MaterialOverrides', {}).values()
            for row in definition.get('measure_appearance', {}).get('source_segments', []):
                yield row['skeleton']
        if definition['native_class'] == '/Script/OfflineGame.OGSharedMotionLibrary':
            for motion in properties['Motions']:
                if motion.get('NativeSequence'):
                    yield motion['NativeSequence']


def object_name(root, relative):
    return root + '/' + relative + '.' + relative.rsplit('/', 1)[-1]


def resolve(order, plans, imports, closure):
    owners = {}
    for pid, (_, _, plan, _) in imports.items():
        project = plans[pid][4]
        for index, row in enumerate(plan['assets']):
            for relative, _ in declared_outputs(row):
                path = object_name(plan['output_root'], relative)
                require((project, path.casefold()) not in owners, 'Duplicate native asset ownership')
                owners[project, path.casefold()] = (pid, index, path)
    required, providers, ordering = {}, {}, {}
    for pid in order:
        if pid not in plans:
            continue
        compilation, _, plan, _, project = plans[pid]
        needed = set(compilation.get('compile_dependencies', []))
        for bundle in plan.get('external_bundles', []):
            provider = bundle['package_id']
            if provider not in plans or plans[provider][4] != project:
                continue
            other = plans[provider][2]
            require(provider in closure[pid] and bundle['asset'] == object_name(other['output_root'], other['bundle_name'])
                    and bundle['version'] == other['version'], 'Compiled external bundle differs from its declared dependency')
            needed.add(provider)
        for path in rig_references(plan):
            require(isinstance(path, str), 'A rig requires a native source path')
            owner = owners.get((project, path.casefold()))
            if owner:
                provider, _, exact = owner
                require(path == exact and (provider == pid or provider in closure[pid]),
                        'Rig binding references an undeclared package or differently cased path')
                if provider != pid:
                    needed.add(provider)
        upstream = set()
        if pid in imports:
            spec, _, source, _ = imports[pid]
            automatic = spec.get('order_by_dependencies', False)
            require(type(automatic) is bool, 'Import dependency ordering must be explicit')
            edges = {}
            rows = source['assets']
            for index, row in enumerate(rows):
                edges[index] = []
                for path in references(row):
                    require(isinstance(path, str), 'A native dependency needs an exact path')
                    owner = owners.get((project, path.casefold()))
                    if owner is None:
                        continue  # The Editor still requires a pinned, typed original.
                    provider, step, exact = owner
                    require(path == exact, 'Native asset dependency has different path casing')
                    if provider == pid:
                        require(automatic or step < index, 'Forward asset reference requires dependency ordering')
                        edges[index].append((step, 1))
                    else:
                        require(provider in closure[pid], 'Native import references an undeclared package')
                        upstream.add(provider)
            ordering[pid] = topo(dict.fromkeys(range(len(rows)), 1), edges, 'native import')
        # A provider may itself consume a produced material, skeleton or bundle.
        for provider in list(upstream):
            upstream.update(providers[provider])
        providers[pid] = upstream
        needed.update(upstream)
        for provider in list(needed):
            needed.update(required[provider])
        required[pid] = [dep for dep in order if dep in needed]
    return required, providers, ordering


def resolve_import(plan, indices, providers, produced):
    sources = {source['path']: source['sha256'] for source in plan['sources']}
    for provider in sorted(providers):
        _, receipt = produced[provider]
        for source in receipt['source_package_inputs'] + receipt['source_native_sidecar_inputs']:
            path = str(Path(source['path']).resolve(strict=True))
            require(sources.setdefault(path, source['sha256']) == source['sha256'],
                    'Original import pin conflicts with its actual produced dependency')
    return {**plan, 'assets': [plan['assets'][i] for i in indices],
            'sources': [{'path': path, 'sha256': stamp} for path, stamp in sorted(sources.items())]}
