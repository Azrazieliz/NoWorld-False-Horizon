"""Shared source contract for real skeletal and motion import, without Editor side effects."""
import hashlib
import json
import math
import re
from pathlib import Path


def require(condition, message):
    if not condition:
        raise ValueError(message)


def conversion_record(row, scope, sources, read_proof):
    """Keep the original and the bytes given to the importer distinct.
    All three files are in the independently pinned job inventory."""
    if 'conversion' not in row:
        return None
    binding = row['conversion']
    original = binding['original']
    source = row['source']
    require(len({item['path'] for item in (source, original, binding)}) == 3 and
            all(item['path'] in sources and item['sha256'] == sources[item['path']]
                for item in (source, original, binding)), 'Conversion inputs or receipt are not pinned')
    proof = read_proof(Path(binding['path']), binding['sha256'])
    request, output = proof['request'], proof['output']
    require(proof.get('schema') == 'noworld.derived-native-input/1' and
            proof.get('native_import_verified') is False and proof.get('installer_grant') is False and
            request['scope'] == scope and request['asset_class'] == row['kind'] and
            request['settings'] == row['settings'] and request['original'] == original and
            Path(original['path']).stat().st_size == original['size'] > 0 and
            output['filename'] == Path(source['path']).name and output['sha256'] == source['sha256'] and
            Path(source['path']).stat().st_size == output['size'] > 0 and
            Path(source['path']).parent == Path(binding['path']).parent and
            isinstance(proof['observed'], dict) and proof['observed'],
            'Derived input was detached from its original, scope, settings or conversion')
    formats = {'glb.image/1': ('model/gltf-binary', ('Texture2D',), ('image.png', 'image.jpg')),
               'glb.material/1': ('model/gltf-binary', ('MaterialInstanceConstant',), ('material.json',)),
               'glb.fbx/1': ('model/gltf-binary', ('StaticMesh', 'SkeletalMesh', 'AnimSequence'), ('selected.fbx',)),
               'flac.pcm-wav/1': ('audio/flac', ('SoundWave',), ('decoded.wav',))}
    mode = request['conversion']['adapter']
    require(mode in formats and original['mime'] == formats[mode][0] and row['kind'] in formats[mode][1]
            and output['filename'] in formats[mode][2], 'Original encoding and derived consumer disagree')
    if mode == 'glb.fbx/1':
        verify_collision_provenance(row, request['conversion'], proof['observed'])
    return proof


def verify_collision_provenance(row, conversion, proof):
    shapes = proof['selected'].get('collision_hulls')
    measured = proof['converted'].get('collision_hulls')
    if 'collision_hulls' not in conversion:
        require(shapes is None and measured is None and
                (row['kind'] != 'StaticMesh' or 'android' not in row or not row['android']['collision']['convex_hulls']),
                'Missing or unrequested GLB collision evidence')
        return
    names = conversion['collision_hulls']
    distinct_names(names, 'Converted UCX inventory')
    require(row['kind'] == 'StaticMesh' and row['settings']['one_convex_hull_per_ucx'] is True and
            row['settings']['combine_meshes'] is False and row['settings']['transform_vertex_to_absolute'] is True and
            row['android']['collision']['trace'] != 'CTF_USE_COMPLEX_AS_SIMPLE' and
            isinstance(shapes, list) and isinstance(measured, list) and
            len(names) == len(shapes) == len(measured) == row['android']['collision']['convex_hulls'] > 0,
            'Source UCX selection does not match the Android native collision contract')
    prefix = 'UCX_' + proof['selected']['node'] + '_'
    for name, shape, observation in zip(names, shapes, measured):
        require(name == shape['node'] == observation['node'] and re.fullmatch(re.escape(prefix) + '[0-9]+', name) and
                exact_count(shape['node_index']) and exact_count(shape['mesh_index']) and
                exact_count(shape['vertices'], 4) and shape['vertices'] == observation['vertices'] and
                exact_count(shape['triangles'], 4) and shape['triangles'] == observation['triangles'] and
                shape['triangles'] == 2 * shape['vertices'] - 4 and observation['closed_convex'] is True and
                re.fullmatch('[0-9a-f]{64}', observation['topology_sha256']) and
                isinstance(observation['world'], list) and len(observation['world']) == 16 and
                all(real(n) for n in observation['world']), 'Retained source collision evidence is incomplete')


def verify_converted_output(proof, evidence):
    if not proof or proof['request']['conversion']['adapter'] != 'glb.fbx/1':
        return
    selected = proof['observed']['selected']
    if proof['request']['asset_class'] == 'AnimSequence':
        require(math.isclose(evidence['duration_seconds'], selected['duration_seconds'], rel_tol=2 ** -21,
                             abs_tol=0.000001) and evidence['sampled_frames'] == selected['last_frame'] and
                evidence['sampled_keys'] == selected['last_frame'] + 1 and
                sorted(evidence['bone_tracks']) == sorted(selected['bones']),
                'Imported take does not retain the selected original duration, frame clock and rig tracks')
    else:
        require(evidence['original_material_slots'] == selected['materials'] and
                sorted(evidence.get('morph_targets', [])) == sorted(selected['morphs']),
                'Imported mesh changed the source material order or original morph targets')


def object_path(value):
    require(isinstance(value, str) and
            re.fullmatch(r'/Game/[A-Za-z0-9_/]+\.[A-Za-z0-9_]+', value),
            'A native dependency requires its exact source-owned object path')
    package, name = value.split('.')
    require(package.rsplit('/', 1)[1] == name, 'Native dependency must name its top-level asset')


def distinct_names(values, label):
    require(isinstance(values, list) and all(isinstance(value, str) and value and
            value.casefold() != 'none' for value in values) and
            len({value.casefold() for value in values}) == len(values),
            label + ' must list distinct actual source names')


def declared_outputs(row):
    outputs = [(row['relative_path'], row['kind'])]
    if row['kind'] == 'SkeletalMesh':
        skeleton = row['settings']['skeleton']
        require(isinstance(skeleton, dict) and set(skeleton) in ({'existing'}, {'create'}),
                'Skeleton must identify either an existing pinned rig or its explicit new output')
        if 'create' in skeleton:
            require(skeleton['create'] == row['relative_path'] + '_Skeleton',
                    'New FBX skeleton must declare the actual adjacent mesh-name_Skeleton output')
            outputs.append((skeleton['create'], 'Skeleton'))
        else:
            object_path(skeleton['existing'])
    return outputs


def validate_motion_settings(row):
    kind, settings = row['kind'], row['settings']
    if kind not in ('SkeletalMesh', 'AnimSequence'):
        return
    common = {'translation_cm', 'rotation_degrees', 'uniform_scale', 'convert_scene',
              'convert_scene_unit', 'force_front_x_axis', 'coordinate_system_policy'}
    booleans = {'convert_scene', 'convert_scene_unit', 'force_front_x_axis'}
    if kind == 'SkeletalMesh':
        required = common | {'skeleton', 'physics_asset', 'normal_import_method',
            'normal_generation_method', 'import_mesh_lods', 'preserve_smoothing_groups',
            'import_meshes_in_bone_hierarchy', 'import_morph_targets', 'expected_morph_targets',
            'material_slots', 'use_t0_as_ref_pose', 'keep_sections_separate'}
        booleans |= {'import_mesh_lods', 'preserve_smoothing_groups', 'import_meshes_in_bone_hierarchy',
                     'import_morph_targets', 'use_t0_as_ref_pose', 'keep_sections_separate'}
    else:
        required = common | {'skeleton', 'animation_length', 'frame_range', 'sample_rate',
            'preserve_local_transform', 'import_custom_attribute', 'remove_redundant_keys',
            'import_bone_tracks', 'expected_bone_tracks', 'enable_root_motion', 'force_root_lock',
            'root_motion_root_lock', 'use_normalized_root_motion_scale', 'loop', 'rate_scale',
            'snap_to_closest_frame_boundary', 'import_meshes_in_bone_hierarchy'}
        booleans |= {'preserve_local_transform', 'import_custom_attribute', 'remove_redundant_keys',
            'import_bone_tracks', 'enable_root_motion', 'force_root_lock', 'use_normalized_root_motion_scale',
            'loop', 'snap_to_closest_frame_boundary', 'import_meshes_in_bone_hierarchy'}
    require(set(settings) == required, 'Exact ' + kind + ' settings required: ' + ', '.join(sorted(required)))
    require(settings['coordinate_system_policy'] in ('KEEP_XYZ_AXES', 'MATCH_UP_AXIS', 'MATCH_UP_FORWARD_AXES'),
            'Explicit source-to-native coordinate policy required')
    for key in booleans:
        require(type(settings[key]) is bool, 'Explicit boolean required: ' + key)
    for key in ('translation_cm', 'rotation_degrees'):
        require(isinstance(settings[key], list) and len(settings[key]) == 3 and
                all(type(n) in (float, int) and math.isfinite(n) and abs(n) <= 3.402823466e38
                    for n in settings[key]), 'Three finite native transform values required: ' + key)
    require(type(settings['uniform_scale']) in (float, int) and math.isfinite(settings['uniform_scale']) and
            0 < settings['uniform_scale'] <= 3.402823466e38, 'Explicit finite positive scale required')
    if kind == 'SkeletalMesh':
        declared_outputs(row)
        if settings['physics_asset'] is not None:
            object_path(settings['physics_asset'])
        require(isinstance(settings['material_slots'], list), 'Each actual material slot requires a binding')
        for path in settings['material_slots']:
            object_path(path)
        distinct_names(settings['expected_morph_targets'], 'Expected morph targets')
        require(settings['import_morph_targets'] or not settings['expected_morph_targets'],
                'Disabled morph import cannot claim morph targets')
        for key in ('normal_import_method', 'normal_generation_method'):
            require(isinstance(settings[key], str) and re.fullmatch('[A-Z][A-Z0-9_]*', settings[key]),
                    'Explicit native normal enum required')
    else:
        object_path(settings['skeleton'])
        require(settings['animation_length'] in
                ('FBXALIT_EXPORTED_TIME', 'FBXALIT_ANIMATED_KEY', 'FBXALIT_SET_RANGE'),
                'Explicit native animation range policy required')
        frame_range = settings['frame_range']
        require(isinstance(frame_range, list) and len(frame_range) == 2 and
                all(type(n) is int and 0 <= n <= 2147483647 for n in frame_range) and
                frame_range[0] <= frame_range[1], 'Exact ordered source frame range required')
        require(settings['animation_length'] == 'FBXALIT_SET_RANGE' or frame_range == [0, 0],
                'Unused frame range must be [0, 0]')
        require(type(settings['sample_rate']) is int and 0 <= settings['sample_rate'] <= 2147483647,
                'Sample rate is an exact integer; zero retains native source-rate selection')
        require(type(settings['rate_scale']) in (int, float) and math.isfinite(settings['rate_scale']) and
                0 < settings['rate_scale'] <= 3.402823466e38, 'Finite positive playback scale required')
        require(settings['root_motion_root_lock'] in ('REF_POSE', 'ANIM_FIRST_FRAME', 'ZERO'),
                'Explicit native root motion lock required')
        distinct_names(settings['expected_bone_tracks'], 'Expected animated bone tracks')
        require(settings['import_bone_tracks'] or not settings['expected_bone_tracks'],
                'Disabled bone import cannot claim animated bone tracks')


# Engine-native mobile production. The profile belongs to the exact source
# operation, not a filename convention or an in-game quality heuristic.
ANDROID_TYPES = ('StaticMesh', 'SkeletalMesh', 'Texture2D')


def exact_count(n, minimum=0):
    return type(n) is int and minimum <= n <= 2147483647


def real(n):
    return type(n) in (float, int) and abs(n) <= 3.402823466e38 and math.isfinite(n)


def same_json(a, b):
    # Python equates True with 1. A recorded native readback cannot.
    return json.dumps(a, allow_nan=False, sort_keys=True) == json.dumps(b, allow_nan=False, sort_keys=True)


def three(values):
    return isinstance(values, list) and len(values) == 3 and all(real(n) for n in values)


def stable_key(value):
    return isinstance(value, str) and re.fullmatch(r'[a-z0-9_./-]+:[a-z0-9_./-]+', value)


def validate_android_plan(plan):
    assets = plan['assets']
    if not any('android' in row for row in assets):
        return  # Historical native source plans are not retroactively optimized.
    for row in assets:
        require(('android' in row) == (row['kind'] in ANDROID_TYPES),
                'Every mesh and texture in this profiled production must have an explicit Android disposition')
        if 'android' in row:
            validate_android_profile(row)


def validate_android_profile(row):
    profile, kind, settings = row['android'], row['kind'], row['settings']
    common = {'schema', 'profile', 'usage'}
    require(isinstance(profile, dict) and profile.get('schema') == 'noworld.android-native-profile/1' and
            stable_key(profile['profile']) and stable_key(profile['usage']) and kind in ANDROID_TYPES,
            'A profiled asset needs an exact native mobile profile and usage key')
    if kind == 'Texture2D':
        require(set(profile) == common | {'max_edge', 'stream_mips'} and
                exact_count(profile['max_edge'], 1) and not (profile['max_edge'] & (profile['max_edge'] - 1)) and
                type(profile['stream_mips']) is bool and type(settings['srgb']) is bool and
                all(isinstance(settings[field], str) and re.fullmatch('[A-Z][A-Z0-9_]*', settings[field])
                    for field in ('mip_gen_settings', 'compression_settings', 'lod_group')),
                'Android texture delivery requires a power-of-two edge, explicit mip, compression and color policy')
        require(not profile['stream_mips'] or settings['mip_gen_settings'] != 'TMGS_NO_MIPMAPS',
                'Streaming texture cannot keep a no-mipmap policy')
        return
    static = kind == 'StaticMesh'
    required = common | {'lod_source', 'lods', 'bounds_cm', 'slot_names'}
    if static:
        required |= {'collision', 'lighting'}
    require(set(profile) == required and profile['lod_source'] in ('authored', 'native_reduction') and
            isinstance(profile['lods'], list) and profile['lods'], 'Explicit geometry and LOD strategy required')
    bounds = profile['bounds_cm']
    require(isinstance(bounds, dict) and set(bounds) == {'center', 'extent', 'tolerance'} and
            three(bounds['center']) and three(bounds['extent']) and min(bounds['extent']) >= 0 and
            max(bounds['extent']) > 0 and real(bounds['tolerance']) and 0 <= bounds['tolerance'] < max(bounds['extent']),
            'Expected mesh bounds relative to its local pivot must be in native centimeters')
    distinct_names(profile['slot_names'], 'Authored material slots')
    require(len(profile['slot_names']) == len(settings['material_slots']) > 0, 'Material slots need exact named bindings')
    for path in settings['material_slots']:
        object_path(path)
    require(type(settings['import_mesh_lods']) is bool, 'Whether to import original LODs must be explicit')
    reducing = profile['lod_source'] == 'native_reduction'
    if reducing:
        require(not settings['import_mesh_lods'] and len(profile['lods']) > 1 and
                (static or not settings['expected_morph_targets']),
                'Native reduction cannot replace source LODs or assume facial correspondence; supply authored LODs')
    elif len(profile['lods']) > 1:
        require(settings['import_mesh_lods'], 'Authored LODs require the source LOD import setting')
    fields = {'max_vertices', 'max_sections'}
    if static:
        fields |= {'max_triangles', 'screen_size'}
        if reducing:
            fields.add('triangle_ratio')
        collision = profile['collision']
        require(isinstance(collision, dict) and set(collision) == {'simple_shapes', 'convex_hulls', 'trace'} and
                exact_count(collision['simple_shapes']) and exact_count(collision['convex_hulls']) and
                isinstance(collision['trace'], str) and re.fullmatch('CTF_[A-Z0-9_]+', collision['trace']),
                'Collision must describe source-owned native shapes, convex hulls and trace policy')
        lighting = profile['lighting']
        require(isinstance(lighting, dict) and (lighting == {'mode': 'dynamic'} or
                (set(lighting) == {'mode', 'uv_channel', 'lightmap_size'} and
                 lighting['mode'] in ('baked', 'hybrid') and exact_count(lighting['uv_channel']) and
                 exact_count(lighting['lightmap_size'], 1) and
                 not (lighting['lightmap_size'] & (lighting['lightmap_size'] - 1)))),
                'Static mesh requires an explicit lighting and lightmap export policy')
    previous = None
    for level in profile['lods']:
        require(isinstance(level, dict) and set(level) == fields and
                all(exact_count(level[n], 1) for n in fields if n.startswith('max_')),
                'Each LOD needs exact positive geometry and section budgets')
        if static:
            for field in (('screen_size', 'triangle_ratio') if reducing else ('screen_size',)):
                require(real(level[field]) and 0 < level[field] <= 1 and
                        (level[field] < previous[field] if previous else level[field] == 1),
                        'LOD screen thresholds and retained triangle fractions must descend from 1')
        previous = level


def android_key(row, asset):
    # A renamed or rebound output, different original, re-export, changed
    # reduction plan or settings must never inherit an old measurement.
    data = {'asset': asset, 'kind': row['kind'], 'settings': row['settings'], 'profile': row['android'],
            'source': row['source'], 'conversion': row.get('conversion'), 'platform': 'Android_ASTC'}
    return hashlib.sha256(json.dumps(data, ensure_ascii=False, sort_keys=True, separators=(',', ':'),
                                     allow_nan=False).encode('utf-8')).hexdigest()


def verify_android_output(row, asset, observed):
    if 'android' not in row:
        require(observed is None, 'Unprofiled output cannot claim mobile resource evidence')
        return
    validate_android_profile(row)
    profile, settings, kind = row['android'], row['settings'], row['kind']
    require(isinstance(observed, dict) and observed.get('request_sha256') == android_key(row, asset) and
            observed.get('schema') == 'noworld.android-native-observation/1' and
            observed.get('cooked') is False and observed.get('device_measured') is False,
            'Mobile resource evidence is missing or belongs to another operation')
    if kind == 'Texture2D':
        require(exact_count(observed['width'], 1) and exact_count(observed['height'], 1) and
                exact_count(observed['max_edge'], 1) and observed['max_edge'] == profile['max_edge'] and
                observed['stream_mips'] is profile['stream_mips'] and observed['srgb'] is settings['srgb'] and
                all(observed[key] == settings[key] for key in ('mip_gen_settings', 'compression_settings', 'lod_group')),
                'Texture import did not preserve the intended Android export policy')
        return
    bounds = profile['bounds_cm']
    require(three(observed['center_cm']) and three(observed['extent_cm']) and min(observed['extent_cm']) >= 0 and
            max(observed['extent_cm']) > 0 and all(abs(a - b) <= bounds['tolerance']
                for field in ('center', 'extent') for a, b in zip(bounds[field], observed[field + '_cm'])),
            'Imported bounds are inconsistent with the authored dimensions, origin or pivot')
    require(profile['slot_names'] == observed['slot_names'] and settings['material_slots'] == observed['material_slots'],
            'Native material order or sharing changed')
    static = kind == 'StaticMesh'
    if static:
        require(observed['collision'] == profile['collision'] and
                all(exact_count(observed['collision'][key]) for key in ('simple_shapes', 'convex_hulls')),
                'Native collision proxy evidence differs from the original application contract')
        require(same_json(observed['lighting'], profile['lighting']), 'Native lightmap assignment changed')
    else:
        require(observed['physics_asset'] == settings['physics_asset'], 'Skeletal collision reference changed')
    levels = observed['lods']
    require(isinstance(levels, list) and len(levels) == len(profile['lods']) and
            same_json(levels[0], observed['retained_base']), 'LOD processing changed or lost original geometry metrics')
    previous = None
    for level, request in zip(levels, profile['lods']):
        require(exact_count(level['vertices'], 1) and level['vertices'] <= request['max_vertices'] and
                exact_count(level['sections'], 1) and level['sections'] <= request['max_sections'] and
                isinstance(level['section_slots'], list) and len(level['section_slots']) == level['sections'] and
                all(exact_count(n) and n < len(settings['material_slots']) for n in level['section_slots']),
                'Native LOD exceeded its geometry or section budget, or lost its material assignments')
        if static:
            require(exact_count(level['triangles'], 1) and level['triangles'] <= request['max_triangles'] and
                    exact_count(level['uv_channels']) and
                    (profile['lighting']['mode'] == 'dynamic' or level['uv_channels'] > profile['lighting']['uv_channel']),
                    'Native LOD exceeded its triangle budget or lacks the declared lightmap UV channel')
        if previous:
            measure = 'triangles' if static else 'vertices'
            require(level[measure] < previous[measure], 'LOD must actually reduce geometric work')
        previous = level
    if static:
        sizes = observed['screen_sizes']
        require(isinstance(sizes, list) and len(sizes) == len(levels) and
                all(real(s) and 0 < s <= 1 and math.isclose(s, level['screen_size'], rel_tol=2**-21, abs_tol=0.0)
                    for s, level in zip(sizes, profile['lods'])) and
                all(b < a for a, b in zip(sizes, sizes[1:])), 'LOD screen transitions changed on native readback')
