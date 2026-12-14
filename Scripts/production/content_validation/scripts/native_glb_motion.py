"""Select actual retained GLB geometry, skeletal takes and facial channels.

Only maps the selected object. Retains the complete original bytes and uses
the existing asset importer and OGSharedMotionLibrary, not a second player.
"""
import copy
import json
import math
from pathlib import Path
import re
import shutil
import struct
import subprocess

from compile_definitions import digest, pinned_file, read
from native_source_conversion import glb, select, span
from validate import require


RUNNER = Path(__file__).resolve().parents[1] / 'native' / 'convert_glb_to_fbx.py'


def names(values, label):
    require(all(isinstance(value, str) and value.strip() and '\0' not in value and value.casefold() != 'none'
                for value in values) and len({value.casefold() for value in values}) == len(values),
            label + ' needs exact, unambiguous original names')
    return values


def access(data, index):
    require(type(index) is int, 'GLB accessor needs its numeric source index')
    _, row = select(data['accessors'], index)
    require(type(row['count']) is int and row['count'] > 0, 'GLB accessor has no original values')
    return row


def scalars(source, data, offset, index):
    row = access(data, index)
    require(row['type'] == 'SCALAR' and row['componentType'] == 5126 and not row.get('normalized') and
            'sparse' not in row and type(row['bufferView']) is int,
            'Native motion requires a directly represented float32 scalar stream')
    _, view = select(data['bufferViews'], row['bufferView'])
    start, size = span(data, row['bufferView'])
    stride, address = view.get('byteStride', 4), row.get('byteOffset', 0)
    require(type(stride) is int and 4 <= stride <= 252 and stride % 4 == 0 and
            type(address) is int and address >= 0 and (start + address) % 4 == 0 and
            address + (row['count'] - 1) * stride + 4 <= size,
            'GLB scalar stream crosses its source view')
    with source.open('rb') as stream:
        stream.seek(offset + start + address)
        remaining = row['count']
        while remaining:
            count = min(remaining, 4096)
            length = count * stride - ((stride - 4) if count == remaining else 0)
            raw = stream.read(length)
            require(len(raw) == length, 'Truncated GLB stream')
            for n in range(count):
                value = struct.unpack_from('<f', raw, n * stride)[0]
                require(math.isfinite(value), 'Nonfinite original GLB sample')
                yield value
            remaining -= count


def selected_node(data, selector):
    node_id, node = select(data['nodes'], selector)
    require(select(data['nodes'], node['name'])[0] == node_id and type(node['mesh']) is int,
            'Conversion requires an unambiguous original mesh node')
    names([node['name']], 'Original mesh node')
    mesh_id, mesh = select(data['meshes'], node['mesh'])
    morphs = names(mesh.get('extras', {}).get('targetNames', []), 'Original target inventory')
    require(mesh['primitives'] and all(len(part.get('targets', [])) == len(morphs)
                                       for part in mesh['primitives']),
            'Every primitive must retain the original named morph inventory')
    return node_id, node, mesh_id, mesh, morphs


def original_clip(source, data, offset, spec, node_id, joints, morphs, face_only=False):
    clip_id, clip = select(data['animations'], spec['clip'])
    names([clip['name']], 'Original clip')
    require(select(data['animations'], clip['name'])[0] == clip_id, 'Original take name is ambiguous')
    seen, transforms, tracks = set(), [], []
    start, end = None, None
    for channel in clip['channels']:
        target = channel['target']
        dest, path = target['node'], target['path']
        require(type(dest) is int and type(channel['sampler']) is int and
                (dest, path) not in seen and not target.get('extensions'),
                'Ambiguous or unsupported original animation channel')
        seen.add((dest, path))
        _, sampler = select(clip['samplers'], channel['sampler'])
        mode = sampler.get('interpolation', 'LINEAR')
        output = access(data, sampler['output'])
        ticks = access(data, sampler['input'])['count']
        times = scalars(source, data, offset, sampler['input'])
        if path == 'weights':
            layer = spec['layer']
            names([layer], 'Facial layer')
            require(dest == node_id and morphs and mode == 'LINEAR' and not tracks and
                    output['count'] == ticks * len(morphs),
                    'Facial channels require one complete linear weight stream on the selected mesh')
            tracks = [{'Layer': layer, 'Morph': morph, 'Keys': []} for morph in morphs]
            values = scalars(source, data, offset, sampler['output'])
        else:
            require(not face_only and dest in joints and path in ('translation', 'rotation', 'scale') and
                    mode in ('LINEAR', 'STEP', 'CUBICSPLINE') and output['componentType'] == 5126 and
                    output['type'] == ('VEC4' if path == 'rotation' else 'VEC3') and
                    output['count'] == ticks * (3 if mode == 'CUBICSPLINE' else 1),
                    'A source take cannot silently drop another rig, object transform or unknown channel')
            transforms.append(channel)
        previous = -1
        for seconds in times:
            require(seconds >= 0 and seconds > previous, 'Original motion times must be strictly ordered')
            if path == 'weights':
                for track in tracks:
                    weight = next(values)
                    require(-1 <= weight <= 1, 'Original facial weight cannot be represented without clipping')
                    track['Keys'].append({'TimeSeconds': seconds, 'Weight': weight})
            else:
                start = seconds if start is None else min(start, seconds)
                end = seconds if end is None else max(end, seconds)
            previous = seconds
    require(bool(tracks) == ('layer' in spec), 'A face target must not be discarded or invented')
    header = {'clip': clip['name'], 'clip_index': clip_id, 'morph_tracks': tracks}
    if face_only:
        require(tracks and not transforms, 'A facial-only route cannot replace skeletal execution')
        header['duration_seconds'] = tracks[0]['Keys'][-1]['TimeSeconds']
        return header, None
    require(transforms and start == 0 and end > 0 and
            all(track['Keys'][-1]['TimeSeconds'] <= end for track in tracks),
            'Selected skeletal and facial channels do not share an exportable source clock')
    fps = spec['fps']
    require(type(fps) is int and fps > 0 and round(end * fps) > 0 and
            math.isclose(end, round(end * fps) / fps, rel_tol=0, abs_tol=max(math.ulp(end), end * 2 ** -23)),
            'The exact original duration must end on the selected native sample clock')
    header.update(duration_seconds=end, fps=fps, last_frame=round(end * fps))
    # Export only the selected rig take. Facial keys go to the original
    # native morph layer, not a second set of baked skeleton curves.
    animation = {'name': clip['name'], 'channels': [], 'samplers': []}
    for channel in transforms:
        animation['channels'].append(dict(channel, sampler=len(animation['samplers'])))
        animation['samplers'].append(clip['samplers'][channel['sampler']])
    return header, animation


def facial(source, target):
    require(set(target) == {'kind', 'definition_id', 'motion_id', 'node', 'clip', 'layer'},
            'Select the original motion, clip, layer and mesh')
    data, offset = glb(source)
    node_id, _, _, _, morphs = selected_node(data, target['node'])
    return original_clip(source, data, offset, target, node_id, (), morphs, face_only=True)[0]


def bind_tracks(plan, definition_id, motion_id, observed, native_path=None):
    rows = [row for row in plan['definitions'] if row['definition_id'] == definition_id and
            row['native_class'] == '/Script/OfflineGame.OGSharedMotionLibrary' and row['system'] == 'motion']
    require(len(rows) == 1, 'Expected one existing native shared motion library')
    motions = [item for item in rows[0]['properties']['Motions'] if item['MotionId'] == motion_id and
               item['SourceClipId'] == observed['clip']]
    require(len(motions) == 1 and motions[0].get('NativeSequence') and
            (native_path is None or motions[0]['NativeSequence'] == native_path),
            'The source clip must belong to this exact selected native motion')
    target = motions[0].setdefault('MorphTracks', [])
    used = {(track['Layer'].casefold(), track['Morph'].casefold()) for track in target}
    for track in observed['morph_tracks']:
        key = track['Layer'].casefold(), track['Morph'].casefold()
        require(key not in used, 'A retained facial channel cannot replace another source track')
        used.add(key)
        target.append(copy.deepcopy(track))
    return len(observed['morph_tracks'])


def select_hulls(data, node_id, node, options, settings):
    """Only operator-selected static geometry from this exact scene. The
    names are Unreal's UCX binding, never permission to synthesize a shell.
    """
    selectors = options['collision_hulls']
    require(isinstance(selectors, list) and selectors and settings['one_convex_hull_per_ucx'] is True and
            settings['combine_meshes'] is False and settings['transform_vertex_to_absolute'] is True and
            re.fullmatch('[A-Za-z0-9_]+', node['name']) and options.get('timeout_seconds'),
            'Source UCX delivery needs exact mesh names, individual shapes, scene transforms and a worker allowance')
    names(selectors, 'Original convex proxies')
    stem = 'UCX_' + node['name'] + '_'
    require(all(re.fullmatch(re.escape(stem) + '[0-9]+', name) for name in selectors) and
            sorted(name for row in data['nodes'] if isinstance((name := row.get('name')), str) and
                   re.fullmatch(re.escape(stem) + '[0-9]+', name, re.IGNORECASE)) == sorted(selectors),
            'Declare each exact source UCX mesh for this render node once')
    shapes, members = [], {node_id}
    for selector in selectors:
        identity, proxy, mesh_id, mesh, morphs = selected_node(data, selector)
        require(identity not in members and mesh_id != node['mesh'] and not morphs and not proxy.get('children') and
                not mesh.get('weights') and not mesh.get('extensions') and 'skin' not in proxy and
                len(mesh['primitives']) == 1, 'Expected one independent static shell for each collision node')
        primitive = mesh['primitives'][0]
        require(primitive.get('mode', 4) == 4 and not primitive.get('extensions') and
                not primitive.get('targets') and 'material' not in primitive and
                set(primitive['attributes']) == {'POSITION'}, 'A convex proxy must contain only indexed position triangles')
        position = access(data, primitive['attributes']['POSITION'])
        indices = access(data, primitive['indices'])
        require(position['type'] == 'VEC3' and position['componentType'] == 5126 and
                position['count'] >= 4 and indices['type'] == 'SCALAR' and
                indices['componentType'] in (5121, 5123, 5125) and
                indices['count'] >= 12 and indices['count'] % 3 == 0,
                'UCX needs a closed triangle mesh with at least four 3D points')
        for item, width in ((position, 12), (indices, {5121: 1, 5123: 2, 5125: 4}[indices['componentType']])):
            require(type(item['bufferView']) is int and not item.get('normalized') and
                    'sparse' not in item and not item.get('extensions'), 'Unsupported UCX stream encoding')
            start, size = span(data, item['bufferView'])
            view = data['bufferViews'][item['bufferView']]
            stride, at = view.get('byteStride', width), item.get('byteOffset', 0)
            unit = 4 if item is position else width
            require(not view.get('extensions') and type(stride) is int and width <= stride <= 252 and
                    stride % unit == 0 and type(at) is int and at >= 0 and (start + at) % unit == 0 and
                    at + (item['count'] - 1) * stride + width <= size, 'UCX stream exceeds its original view')
        shapes.append({'node': selector, 'node_index': identity, 'mesh_index': mesh_id,
                       'vertices': position['count'], 'triangles': indices['count'] // 3})
        members.add(identity)

    # Resolve each ancestor once. Ambiguous parentage, scene substitution or
    # dropping a motion channel would change the collision frame silently.
    parents = {}
    for parent, obj in enumerate(data['nodes']):
        for child in obj.get('children', []):
            require(type(child) is int and 0 <= child < len(data['nodes']), 'Invalid source scene hierarchy')
            parents.setdefault(child, []).append(parent)
    require('scene' in data or len(data['scenes']) == 1, 'Select one original collision scene')
    scene_id = data.get('scene', 0)
    require(type(scene_id) is int, 'Expected an exact default scene index')
    roots = select(data['scenes'], scene_id)[1]['nodes']
    require(all(type(value) is int for value in roots) and len(roots) == len(set(roots)),
            'Ambiguous roots in the selected original scene')
    roots = set(roots)
    visited = set()
    for identity in members:
        chain = set()
        while identity not in visited:
            require(identity not in chain and not data['nodes'][identity].get('extensions') and
                    'skin' not in data['nodes'][identity], 'Only a static unambiguous collision transform is supported')
            chain.add(identity)
            if identity in roots:
                require(identity not in parents, 'Root collision frame is also parented')
                break
            ancestors = parents.get(identity, [])
            require(len(ancestors) == 1, 'Collision and render nodes must belong to one original scene')
            identity = ancestors[0]
        visited.update(chain)
    for animation in data.get('animations', []):
        require(all(channel['target']['node'] not in visited for channel in animation['channels']),
                'An animated transform cannot be discarded to make a static collision proxy')
    return shapes


def selection(source, request):
    options, settings, kind = request['conversion'], request['settings'], request['asset_class']
    data, offset = glb(source)
    node_id, node, mesh_id, mesh, morphs = selected_node(data, options['node'])
    require((kind != 'StaticMesh') == ('skin' in node) and (kind != 'StaticMesh' or not morphs),
            'Static, skinned and facial sources require their matching native representations')
    joints, bones, slots = [], [], []
    if 'skin' in node:
        require(type(node['skin']) is int, 'Expected original skin index')
        _, skin = select(data['skins'], node['skin'])
        joints = skin['joints']
        require(joints and all(type(index) is int for index in joints), 'Invalid original skin inventory')
        bones = names([select(data['nodes'], index)[1]['name'] for index in joints], 'Original joints')
    vertices = triangles = 0
    for primitive in mesh['primitives']:
        require(primitive.get('mode', 4) == 4 and not primitive.get('extensions') and
                ('skin' not in node or {'JOINTS_0', 'WEIGHTS_0'} <= set(primitive['attributes'])),
                'Only explicit source triangles and skinned influence sets can enter this conversion')
        positions = access(data, primitive['attributes']['POSITION'])
        require(positions['type'] == 'VEC3', 'A source position requires three components')
        vertices += positions['count']
        count = access(data, primitive['indices'])['count'] if 'indices' in primitive else positions['count']
        require(count % 3 == 0, 'Incomplete GLB triangle')
        triangles += count // 3
        if 'material' in primitive:
            require(type(primitive['material']) is int, 'Invalid original material index')
            _, material = select(data['materials'], primitive['material'])
            name = material['name']
            require(select(data['materials'], name)[0] == primitive['material'], 'Ambiguous original material')
            if name not in slots:
                slots.append(name)
        else:
            require(all('material' not in row for row in mesh['primitives']),
                    'Mixed unbound and bound material slots need an explicit source repair')
    names(slots, 'Original material slots')
    result = {'node_index': node_id, 'node': node['name'], 'mesh_index': mesh_id, 'bones': bones,
              'morphs': morphs, 'materials': slots, 'vertex_capacity': vertices, 'triangles': triangles}
    if kind == 'AnimSequence':
        require(set(options) <= {'adapter', 'tool', 'timeout_seconds', 'node', 'clip', 'fps', 'motion_id', 'layer'}
                and settings['animation_length'] == 'FBXALIT_EXPORTED_TIME' and
                settings['sample_rate'] == options['fps'] and settings['import_bone_tracks'] and
                set(bones) == set(settings['expected_bone_tracks']),
                'The selected take must retain its complete original rig and explicit sampling clock')
        clock, animation = original_clip(source, data, offset, options, node_id, joints, morphs)
        names([options['motion_id']], 'Native motion')
        result.update(clock)
        data['animations'] = [animation]
    else:
        allowed = {'adapter', 'tool', 'timeout_seconds', 'node'}
        if kind == 'StaticMesh' and 'collision_hulls' in options:
            allowed.add('collision_hulls')
            result['collision_hulls'] = select_hulls(data, node_id, node, options, settings)
        require(set(options) <= allowed and
                len(settings['material_slots']) == len(slots) and not settings['import_mesh_lods'],
                'Expected one source mesh and all authored material dependencies')
        if kind == 'SkeletalMesh':
            require(settings['expected_morph_targets'] == morphs, 'The importer must retain every original target')
        data.pop('animations', None)
    return data, offset, result


def original_view(source, data, offset, path):
    """Keep the original BIN chunk byte for byte; only the selected takes
    change in this private, non-retained converter input."""
    meta = json.dumps(data, ensure_ascii=False, allow_nan=False, sort_keys=True,
                      separators=(',', ':')).encode('utf-8')
    meta += b' ' * (-len(meta) % 4)
    size = 20 + len(meta) + 8 + source.stat().st_size - offset
    require(size < 2 ** 32, 'The selected view must fit the GLB 2.0 length field')
    with path.open('xb') as writer, source.open('rb') as original:
        writer.write(struct.pack('<4sIII4s', b'glTF', 2, size, len(meta), b'JSON'))
        writer.write(meta)
        original.seek(offset - 8)
        shutil.copyfileobj(original, writer, 1 << 20)
    require(path.stat().st_size == size, 'The converter input is incomplete')


def confirm(source, request, exported, proof):
    _, _, observed = selection(source, request)
    require(observed == proof['selected'], 'The original mesh, skin, facial tracks or clock changed')
    report = proof['converted']
    kind = request['asset_class']
    require(report.get('schema') == 'noworld.local-glb-fbx/1' and report['source_sha256'] ==
            request['original']['sha256'] and report['asset_class'] == kind and
            report['node'] == observed['node'] and report['fbx_sha256'] == digest(exported) and
            report['runner_sha256'] == request['runner_sha256'] and
            report['materials'] == observed['materials'] and report['morphs'] == observed['morphs'] and
            sorted(report['bones']) == sorted(observed['bones']) and
            0 < report['vertices'] <= observed['vertex_capacity'] and report['triangles'] == observed['triangles'],
            'Local conversion no longer agrees with the exact selected topology or rig')
    if kind == 'AnimSequence':
        require(report['clip'] == observed['clip'] and report['fps'] == observed['fps'] and
                report['first_frame'] == 0 and report['last_frame'] == observed['last_frame'],
                'Converted action differs from the exact selected source take or clock')
    if 'collision_hulls' in observed:
        reports = report['collision_hulls']
        require(isinstance(reports, list) and len(reports) == len(observed['collision_hulls']) and
                all(row['node'] == shape['node'] and row['vertices'] == shape['vertices'] and
                    row['triangles'] == shape['triangles'] and row['closed_convex'] is True and
                    re.fullmatch('[0-9a-f]{64}', row['topology_sha256']) and
                    len(row['world']) == 16 and all(type(n) in (float, int) and math.isfinite(n) for n in row['world'])
                    for row, shape in zip(reports, observed['collision_hulls'])),
                'Converted collision inventory differs from the original render selection')
    else:
        require('collision_hulls' not in report, 'Undeclared converted collision geometry')
    with exported.open('rb') as stream:
        require(stream.read(23) == b'Kaydara FBX Binary  \x00\x1a\x00', 'Binary FBX export is incomplete')


def export(source, request, scratch, prepared):
    options = request['conversion']
    data, offset, selected = selection(source, request)
    view = scratch / 'selected.glb'
    original_view(source, data, offset, view)
    del data
    exported = prepared / 'selected.fbx'
    observed = scratch / 'converted.json'
    specification = scratch / 'job.json'
    job = {'schema': 'noworld.local-glb-selection/1', 'input': str(view), 'output': str(exported),
           'report': str(observed), 'view_sha256': digest(view), 'original_sha256': request['original']['sha256'],
           'runner_sha256': request['runner_sha256'], 'asset_class': request['asset_class'],
           'selected': {key: value for key, value in selected.items() if key != 'morph_tracks'}}
    specification.write_text(json.dumps(job, allow_nan=False), encoding='utf-8')
    tool = pinned_file(options['tool']['path'], options['tool']['sha256'])
    runner = pinned_file(str(RUNNER), request['runner_sha256'])
    args = [str(tool), '--background', '--factory-startup', '--disable-autoexec',
            '--python-exit-code', '17', '--python', str(runner), '--', str(specification), digest(specification)]
    with (prepared / 'conversion.log').open('xb') as log:
        try:
            status = subprocess.run(args, cwd=scratch, stdin=subprocess.DEVNULL, stdout=log,
                                    stderr=subprocess.STDOUT, timeout=options.get('timeout_seconds'))
        except subprocess.TimeoutExpired as exc:
            raise ValueError('The selected offline geometry conversion exceeded its allowance') from exc
    require(status.returncode == 0 and observed.is_file() and not observed.is_symlink() and
            exported.is_file() and not exported.is_symlink() and digest(view) == job['view_sha256'] and
            digest(source) == job['original_sha256'], 'The pinned geometry tool did not preserve the selected view')
    result = read(observed)[0]
    require(result['view_sha256'] == job['view_sha256'], 'The converter reported another selected source')
    proof = {'selected': selected, 'converted': result}
    confirm(source, request, exported, proof)
    return exported, proof
