"""Shared source contract for real skeletal and motion import, without Editor side effects."""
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
    return proof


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
