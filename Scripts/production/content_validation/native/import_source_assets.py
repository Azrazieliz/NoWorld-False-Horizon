"""Actual source-to-UAsset worker, run only in an explicitly launched existing Editor."""
import hashlib
import json
import math
import os
import re
import sys
import uuid
from pathlib import Path
import unreal

sys.path.insert(0, str(Path(__file__).resolve().parent))
from native_asset_contract import (android_key, conversion_record, declared_outputs, same_json, validate_android_plan,
                                   validate_motion_settings, verify_android_output, verify_converted_output)
from native_production_lock import claim_authorized_worker


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    result = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            result.update(block)
    return result.hexdigest()


def read(path, expected_sha256=None):
    def fields(items):
        result = {}
        for key, value in items:
            require(key not in result, 'Duplicate import plan field: ' + key)
            result[key] = value
        return result
    def nonfinite(value):
        raise ValueError('Nonfinite import input: ' + value)
    raw = path.read_bytes()
    if expected_sha256 is not None:
        require(hashlib.sha256(raw).hexdigest() == expected_sha256, 'Import plan differs from the authorized launch bytes')
    return json.loads(raw.decode('utf-8-sig'), object_pairs_hook=fields, parse_constant=nonfinite)


def file_pin(path):
    return {'path': str(path), 'sha256': digest(path), 'bytes': str(path.stat().st_size)}


def exact_fields(settings, expected):
    require(set(settings) == set(expected), 'Import settings must explicitly provide exactly: ' + ', '.join(expected))


def vector(value):
    require(isinstance(value, list) and len(value) == 3 and
            all(type(n) in (int, float) and math.isfinite(n) for n in value), 'Expected three finite source transform values')
    return value


def enum(enum_type, name):
    require(isinstance(name, str) and re.fullmatch('[A-Z][A-Z0-9_]*', name) and hasattr(enum_type, name),
            'Unsupported exact native enum name: ' + str(name))
    return getattr(enum_type, name)


def native_source(path, expected_class, project, sources, produced):
    require(isinstance(path, str) and re.fullmatch(r'/Game/[A-Za-z0-9_/]+\.[A-Za-z0-9_]+', path),
            'A native dependency requires an exact existing source-owned object')
    package, name = path.split('.')
    require(package.rsplit('/', 1)[1] == name, 'Dependency must identify the actual top-level native asset')
    source = project.parent / 'Content' / (package.removeprefix('/Game/') + '.uasset')
    expected = sources.get(str(source), produced.get(str(source)))
    require(expected and digest(source) == expected, 'Native dependency is not pinned or produced earlier by this exact job')
    loaded = unreal.EditorAssetLibrary.load_asset(path)
    require(isinstance(loaded, expected_class), 'Actual native dependency has another type or is unavailable: ' + path)
    require(package not in {item.get_path_name() for item in unreal.EditorLoadingAndSavingUtils.get_dirty_content_packages()},
            'Native dependency has uncommitted in-memory changes: ' + path)
    return loaded


def material_instance(source, destination, leaf, project, sources, produced):
    description = read(source)
    exact_fields(description, ('schema', 'parent', 'scalars', 'vectors', 'textures'))
    require(description['schema'] == 'noworld.material-instance/1', 'Actual material instance source is required')
    parent = native_source(description['parent'], unreal.MaterialInterface, project, sources, produced)
    factory = unreal.MaterialInstanceConstantFactoryNew()
    factory.set_editor_property('initial_parent', parent)
    instance = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
        leaf, destination, unreal.MaterialInstanceConstant, factory)
    require(isinstance(instance, unreal.MaterialInstanceConstant), 'Native material instance creation failed')
    editor = unreal.MaterialEditingLibrary
    available = {'scalars': editor.get_scalar_parameter_names(parent),
                 'vectors': editor.get_vector_parameter_names(parent),
                 'textures': editor.get_texture_parameter_names(parent)}
    for kind in ('scalars', 'vectors', 'textures'):
        values = description[kind]
        require(isinstance(values, dict), 'Material parameters must identify actual named values')
        names = {str(name).casefold(): str(name) for name in available[kind]}
        seen = set()
        for requested, value in values.items():
            folded = requested.casefold()
            require(folded not in seen and folded in names, 'Material parameter is duplicate or absent from the actual parent')
            seen.add(folded)
            parameter = names[folded]
            if kind == 'scalars':
                require(type(value) in (int, float) and math.isfinite(value) and abs(value) <= 3.402823466e38,
                        'Material scalar must fit the actual native finite float representation')
                success = editor.set_material_instance_scalar_parameter_value(instance, parameter, value)
            elif kind == 'vectors':
                require(isinstance(value, list) and len(value) == 4 and
                        all(type(n) in (int, float) and math.isfinite(n) and abs(n) <= 3.402823466e38 for n in value),
                        'Material vector must contain four finite native float components in linear space')
                success = editor.set_material_instance_vector_parameter_value(instance, parameter, unreal.LinearColor(*value))
            else:
                texture = native_source(value, unreal.Texture, project, sources, produced)
                success = editor.set_material_instance_texture_parameter_value(instance, parameter, texture)
            require(success, 'Native material rejected an actual source parameter: ' + parameter)
    editor.update_material_instance(instance)
    return instance


def android_resource(asset, row, expected, before_save=None):
    """Derive only the new native output. The second pass is read-only.

    Measurements concern the actual imported editor object, not a purported
    cooked stream, device residency, visual acceptance or frame-rate result.
    """
    profile, kind, settings = row['android'], row['kind'], row['settings']
    derive = before_save is None
    result = {'schema': 'noworld.android-native-observation/1', 'request_sha256': android_key(row, expected),
              'cooked': False, 'device_measured': False}
    if kind == 'Texture2D':
        if derive:
            asset.set_editor_property('max_texture_size', profile['max_edge'])
            asset.set_editor_property('never_stream', not profile['stream_mips'])
        require(not asset.get_editor_property('virtual_texture_streaming'),
                'A virtual texture needs a separate residency and tile contract')
        result.update(width=asset.blueprint_get_size_x(), height=asset.blueprint_get_size_y(),
                      max_edge=asset.get_editor_property('max_texture_size'),
                      stream_mips=not asset.get_editor_property('never_stream'),
                      srgb=asset.get_editor_property('srgb'))
        for field, enum_type in (('compression_settings', unreal.TextureCompressionSettings),
                                 ('lod_group', unreal.TextureGroup), ('mip_gen_settings', unreal.TextureMipGenSettings)):
            require(asset.get_editor_property(field) == enum(enum_type, settings[field]),
                    'Texture delivery setting changed: ' + field)
            result[field] = settings[field]
    else:
        measure_geometry(asset, row, result, before_save)
    verify_android_output(row, expected, result)
    if not derive:
        require(same_json(before_save, result), 'Native save changed the measured Android resource')
    return result


def measure_geometry(asset, row, result, before_save):
    profile, settings = row['android'], row['settings']
    static = row['kind'] == 'StaticMesh'
    tools = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem if static else unreal.SkeletalMeshEditorSubsystem)
    require(tools is not None, 'The native mesh editor subsystem is unavailable')

    def level(index):
        sections = asset.get_num_sections(index) if static else tools.get_num_sections(asset, index)
        measured = {'vertices': asset.get_num_vertices(index) if static else tools.get_num_verts(asset, index),
                    'sections': sections,
                    'section_slots': [tools.get_lod_material_slot(asset, index, section) for section in range(sections)]}
        if static:
            measured.update(triangles=asset.get_num_triangles(index), uv_channels=tools.get_num_uv_channels(asset, index))
        return measured

    require(tools.get_lod_count(asset) > 0, 'No source geometry was imported')
    result['retained_base'] = level(0) if before_save is None else before_save['retained_base']
    lods = profile['lods']
    if before_save is None and profile['lod_source'] == 'native_reduction':
        require(tools.get_lod_count(asset) == 1, 'Cannot overwrite an authored LOD chain')
        if static:
            reductions = [unreal.StaticMeshReductionSettings(percent_triangles=spec['triangle_ratio'],
                                                             screen_size=spec['screen_size']) for spec in lods]
            options = unreal.StaticMeshReductionOptions(auto_compute_lod_screen_size=False,
                                                        reduction_settings=reductions)
            require(tools.set_lods(asset, options) > 0 and tools.get_lod_count(asset) == len(lods) and
                    tools.set_lod_screen_sizes(asset, [spec['screen_size'] for spec in lods]),
                    'Native static mesh LOD generation did not complete as requested')
        else:
            # Do not regenerate imported geometry or the original base.
            require(tools.regenerate_lod(asset, len(lods), False, False),
                    'Native skeletal mesh LOD generation did not complete')
    if static:
        lighting = profile['lighting']
        result['lighting'] = {'mode': lighting['mode']}
        if lighting['mode'] != 'dynamic':
            if before_save is None:
                asset.set_editor_property('light_map_coordinate_index', lighting['uv_channel'])
                asset.set_editor_property('light_map_resolution', lighting['lightmap_size'])
            result['lighting'].update(uv_channel=asset.get_editor_property('light_map_coordinate_index'),
                                      lightmap_size=asset.get_editor_property('light_map_resolution'))
        body = asset.get_editor_property('body_setup')
        trace = profile['collision']['trace']
        require(body and body.get_editor_property('collision_trace_flag') == enum(unreal.CollisionTraceFlag, trace),
                'Imported collision behavior must match the declared trace policy')
        result['collision'] = {'simple_shapes': tools.get_simple_collision_count(asset),
                               'convex_hulls': tools.get_convex_collision_count(asset), 'trace': trace}
        result['screen_sizes'] = list(tools.get_lod_screen_sizes(asset))
        require(asset.get_num_lods() == len(lods), 'Native static mesh LOD data is incomplete')
    else:
        physics = asset.get_editor_property('physics_asset')
        result['physics_asset'] = physics.get_path_name() if physics else None
        require(sorted(str(name).casefold() for name in asset.get_all_morph_target_names()) ==
                sorted(name.casefold() for name in settings['expected_morph_targets']),
                'Native mesh processing changed the source morph bindings')
    require(tools.get_lod_count(asset) == len(lods), 'Imported LOD count differs from the declared strategy')
    result['lods'] = [level(index) for index in range(len(lods))]
    slots = list(asset.get_editor_property('static_materials' if static else 'materials'))
    result['slot_names'] = [str(slot.get_editor_property('imported_material_slot_name')) for slot in slots]
    result['material_slots'] = [slot.get_editor_property('material_interface').get_path_name() for slot in slots]
    bounds = asset.get_bounds() if static else asset.get_imported_bounds()
    result['center_cm'] = [bounds.origin.x, bounds.origin.y, bounds.origin.z]
    result['extent_cm'] = [bounds.box_extent.x, bounds.box_extent.y, bounds.box_extent.z]


def import_one(row, scope, project, sources, produced):
    name = row['relative_path']
    require(re.fullmatch(r'[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)*', name), 'Invalid native output name')
    package = scope + '/' + name
    destination, leaf = package.rsplit('/', 1)
    expected = package + '.' + leaf
    require(not unreal.EditorAssetLibrary.does_asset_exist(expected), 'Native import cannot overwrite: ' + expected)
    source = Path(row['source']['path'])
    require(str(source) in sources and row['source']['sha256'] == sources[str(source)] and
            digest(source) == row['source']['sha256'], 'Actual import source changed')
    conversion = conversion_record(row, scope, sources, read)

    def mark_origin(imported):
        unreal.EditorAssetLibrary.set_metadata_tag(imported, 'NoWorld.SourceSHA256', row['source']['sha256'])
        if 'android' in row and imported.get_path_name() == expected:
            unreal.EditorAssetLibrary.set_metadata_tag(imported, 'NoWorld.AndroidProfileSHA256', android_key(row, expected))
        if conversion:
            original = conversion['request']['original']
            unreal.EditorAssetLibrary.set_metadata_tag(imported, 'NoWorld.OriginalSourceSHA256', original['sha256'])
            unreal.EditorAssetLibrary.set_metadata_tag(imported, 'NoWorld.OriginalSourceMime', original['mime'])
            unreal.EditorAssetLibrary.set_metadata_tag(imported, 'NoWorld.ConversionReceiptSHA256', row['conversion']['sha256'])

    settings = row['settings']
    kind = row['kind']
    validate_motion_settings(row)
    declared = {scope + '/' + name + '.' + name.rsplit('/', 1)[-1]: output_kind
                for name, output_kind in declared_outputs(row)}
    for path in declared:
        require(not unreal.EditorAssetLibrary.does_asset_exist(path), 'Declared import output already exists: ' + path)
    dirty_before = {package.get_path_name() for package in unreal.EditorLoadingAndSavingUtils.get_dirty_content_packages()}
    options = None
    materials = []
    asset = None
    skeleton = None
    physics = None
    companions = []
    evidence = {}
    if kind == 'Texture2D':
        require(source.suffix.lower() in ('.png', '.tga', '.jpg', '.jpeg', '.bmp', '.exr'), 'Unsupported texture source format')
        exact_fields(settings, ('srgb', 'compression_settings', 'lod_group', 'mip_gen_settings'))
        require(type(settings['srgb']) is bool, 'Texture color space must be explicit')
        factory = unreal.TextureFactory()
        asset_class = unreal.Texture2D
    elif kind == 'SoundWave':
        require(source.suffix.lower() == '.wav', 'Only actual WAV source is admitted by this adapter')
        exact_fields(settings, ('looping', 'volume', 'pitch'))
        require(type(settings['looping']) is bool and type(settings['volume']) in (int, float) and
                type(settings['pitch']) in (int, float) and math.isfinite(settings['volume']) and
                math.isfinite(settings['pitch']) and settings['volume'] >= 0 and settings['pitch'] > 0,
                'Explicit finite sound playback settings are required')
        factory = unreal.SoundFactory()
        factory.set_editor_property('auto_create_cue', False)
        asset_class = unreal.SoundWave
    elif kind == 'StaticMesh':
        require(source.suffix.lower() == '.fbx', 'Only actual FBX source is admitted by this mesh adapter')
        exact_fields(settings, ('translation_cm', 'rotation_degrees', 'uniform_scale', 'combine_meshes',
                                'generate_lightmap_uvs', 'import_mesh_lods', 'normal_import_method',
                                'transform_vertex_to_absolute', 'one_convex_hull_per_ucx', 'material_slots'))
        require(type(settings['uniform_scale']) in (int, float) and math.isfinite(settings['uniform_scale']) and
                settings['uniform_scale'] > 0, 'Actual source scale must be finite and positive')
        for key in ('combine_meshes', 'generate_lightmap_uvs', 'import_mesh_lods',
                    'transform_vertex_to_absolute', 'one_convex_hull_per_ucx'):
            require(type(settings[key]) is bool, 'Mesh import options must be explicit booleans')
        require(isinstance(settings['material_slots'], list), 'Each actual mesh material slot must be explicitly bound')
        materials = [native_source(path, unreal.MaterialInterface, project, sources, produced) for path in settings['material_slots']]
        factory = unreal.FbxFactory()
        options = unreal.FbxImportUI()
        for key, value in (('automated_import_should_detect_type', False), ('import_mesh', True),
                           ('import_as_skeletal', False), ('import_animations', False),
                           ('import_materials', False), ('import_textures', False)):
            options.set_editor_property(key, value)
        options.set_editor_property('mesh_type_to_import', unreal.FBXImportType.FBXIT_STATIC_MESH)
        data = options.get_editor_property('static_mesh_import_data')
        for key in ('combine_meshes', 'generate_lightmap_uvs', 'import_mesh_lods',
                    'transform_vertex_to_absolute', 'one_convex_hull_per_ucx'):
            data.set_editor_property(key, settings[key])
        data.set_editor_property('auto_generate_collision', False)
        data.set_editor_property('build_nanite', False)
        data.set_editor_property('import_translation', unreal.Vector(*vector(settings['translation_cm'])))
        pitch, yaw, roll = vector(settings['rotation_degrees'])
        data.set_editor_property('import_rotation', unreal.Rotator(pitch=pitch, yaw=yaw, roll=roll))
        data.set_editor_property('import_uniform_scale', settings['uniform_scale'])
        data.set_editor_property('normal_import_method', enum(unreal.FBXNormalImportMethod, settings['normal_import_method']))
        asset_class = unreal.StaticMesh
    elif kind in ('SkeletalMesh', 'AnimSequence'):
        require(source.suffix.lower() == '.fbx', 'Actual skeletal and motion import requires original FBX source')
        factory = unreal.FbxFactory()
        options = unreal.FbxImportUI()
        is_mesh = kind == 'SkeletalMesh'
        for key, value in (('automated_import_should_detect_type', False), ('import_mesh', is_mesh),
                           ('import_as_skeletal', True), ('import_animations', not is_mesh),
                           ('import_materials', False), ('import_textures', False), ('create_physics_asset', False)):
            options.set_editor_property(key, value)
        options.set_editor_property('mesh_type_to_import',
            unreal.FBXImportType.FBXIT_SKELETAL_MESH if is_mesh else unreal.FBXImportType.FBXIT_ANIMATION)
        if is_mesh:
            reference = settings['skeleton'].get('existing')
            skeleton = native_source(reference, unreal.Skeleton, project, sources, produced) if reference else None
            physics = native_source(settings['physics_asset'], unreal.PhysicsAsset, project, sources, produced) \
                if settings['physics_asset'] is not None else None
            options.set_editor_property('physics_asset', physics)
            options.set_editor_property('override_full_name', True)
            materials = [native_source(path, unreal.MaterialInterface, project, sources, produced)
                         for path in settings['material_slots']]
            data = options.get_editor_property('skeletal_mesh_import_data')
            for key in ('import_mesh_lods', 'preserve_smoothing_groups', 'import_meshes_in_bone_hierarchy',
                        'import_morph_targets', 'use_t0_as_ref_pose', 'keep_sections_separate'):
                data.set_editor_property(key, settings[key])
            data.set_editor_property('update_skeleton_reference_pose', False)
            data.set_editor_property('import_content_type', unreal.FBXImportContentType.FBXICT_ALL)
            data.set_editor_property('reorder_material_to_fbx_order', True)
            data.set_editor_property('normal_import_method', enum(unreal.FBXNormalImportMethod, settings['normal_import_method']))
            data.set_editor_property('normal_generation_method', enum(unreal.FBXNormalGenerationMethod, settings['normal_generation_method']))
            asset_class = unreal.SkeletalMesh
        else:
            skeleton = native_source(settings['skeleton'], unreal.Skeleton, project, sources, produced)
            options.set_editor_property('override_animation_name', leaf)
            data = options.get_editor_property('anim_sequence_import_data')
            for key in ('preserve_local_transform', 'import_custom_attribute', 'remove_redundant_keys',
                        'import_bone_tracks', 'snap_to_closest_frame_boundary', 'import_meshes_in_bone_hierarchy'):
                data.set_editor_property(key, settings[key])
            data.set_editor_property('animation_length', enum(unreal.FBXAnimationLengthImportType, settings['animation_length']))
            data.set_editor_property('frame_import_range', unreal.Int32Interval(min=settings['frame_range'][0], max=settings['frame_range'][1]))
            data.set_editor_property('use_default_sample_rate', False)
            data.set_editor_property('custom_sample_rate', settings['sample_rate'])
            data.set_editor_property('add_curve_metadata_to_skeleton', False)
            data.set_editor_property('do_not_import_curve_with_zero', False)
            asset_class = unreal.AnimSequence
        options.set_editor_property('skeleton', skeleton)
        for key in ('convert_scene', 'convert_scene_unit', 'force_front_x_axis'):
            data.set_editor_property(key, settings[key])
        data.set_editor_property('coordinate_system_policy', enum(unreal.CoordinateSystemPolicy, settings['coordinate_system_policy']))
        data.set_editor_property('import_translation', unreal.Vector(*vector(settings['translation_cm'])))
        pitch, yaw, roll = vector(settings['rotation_degrees'])
        data.set_editor_property('import_rotation', unreal.Rotator(pitch=pitch, yaw=yaw, roll=roll))
        data.set_editor_property('import_uniform_scale', settings['uniform_scale'])
    elif kind == 'MaterialInstanceConstant':
        require(source.suffix.lower() == '.json', 'Material instance source must be its actual JSON construction')
        exact_fields(settings, ())
        asset_class = unreal.MaterialInstanceConstant
        asset = material_instance(source, destination, leaf, project, sources, produced)
    else:
        raise ValueError('Unsupported native asset kind; a real source adapter is required')
    if asset is None:
        task = unreal.AssetImportTask()
        for key, value in (('filename', str(source)), ('destination_path', destination), ('destination_name', leaf),
                           ('automated', True), ('async_', False), ('replace_existing', False),
                           ('replace_existing_settings', False), ('save', False), ('factory', factory)):
            task.set_editor_property(key, value)
        if options is not None:
            task.set_editor_property('options', options)
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        objects = list(task.get_objects())
        # A skeletal FBX can create its explicitly declared companion Skeleton.
        # Some factories report only the primary object; the full asset registry
        # and final package inventory below must still equal the declared outputs.
        reported = {unreal.EditorAssetLibrary.get_path_name_for_loaded_asset(obj) for obj in objects}
        reported.update(task.get_editor_property('imported_object_paths'))
        require(expected in reported and reported <= set(declared),
                'Importer produced another object; preserve partial output for diagnosis')
        asset = unreal.EditorAssetLibrary.load_asset(expected)
        for path, output_kind in declared.items():
            if path == expected:
                continue
            companion = unreal.EditorAssetLibrary.load_asset(path)
            require(output_kind == 'Skeleton' and isinstance(companion, unreal.Skeleton),
                    'FBX importer did not create its declared original skeleton')
            companions.append((companion, path, output_kind))
    require(isinstance(asset, asset_class) and unreal.EditorAssetLibrary.get_path_name_for_loaded_asset(asset) == expected,
            'Native producer returned another object path or class')
    if kind == 'Texture2D':
        asset.set_editor_property('srgb', settings['srgb'])
        asset.set_editor_property('compression_settings', enum(unreal.TextureCompressionSettings, settings['compression_settings']))
        asset.set_editor_property('lod_group', enum(unreal.TextureGroup, settings['lod_group']))
        asset.set_editor_property('mip_gen_settings', enum(unreal.TextureMipGenSettings, settings['mip_gen_settings']))
    elif kind == 'SoundWave':
        for key in ('looping', 'volume', 'pitch'):
            asset.set_editor_property(key, settings[key])
    elif kind == 'StaticMesh':
        require(len(asset.get_editor_property('static_materials')) == len(materials),
                'Actual mesh material slots differ from the explicit source mapping')
        for index, value in enumerate(materials):
            asset.set_material(index, value)
    elif kind == 'SkeletalMesh':
        actual_skeleton = asset.get_editor_property('skeleton')
        if companions:
            skeleton = companions[0][0]
        require(actual_skeleton == skeleton and isinstance(skeleton, unreal.Skeleton),
                'Imported mesh is bound to another skeleton')
        require(asset.get_editor_property('physics_asset') == physics, 'Importer substituted an undeclared physics asset')
        slots = list(asset.get_editor_property('materials'))
        require(len(slots) == len(materials), 'Imported skeletal material slots differ from the explicit source mapping')
        for slot, material in zip(slots, materials):
            slot.set_editor_property('material_interface', material)
        asset.set_editor_property('materials', slots)
        morphs = [str(name) for name in asset.get_all_morph_target_names()]
        require({name.casefold() for name in morphs} ==
                {name.casefold() for name in settings['expected_morph_targets']},
                'Imported morph targets differ from the actual authored source inventory')
        evidence = {'skeleton': skeleton.get_path_name(), 'morph_targets': morphs,
                    'material_slots': [str(slot.get_editor_property('material_slot_name')) for slot in slots],
                    'physics_asset': physics.get_path_name() if physics else None}
    elif kind == 'AnimSequence':
        require(asset.get_editor_property('skeleton') == skeleton, 'Imported motion is bound to another skeleton')
        tracks = [str(name) for name in asset.get_editor_property('animation_track_names')]
        require({name.casefold() for name in tracks} ==
                {name.casefold() for name in settings['expected_bone_tracks']},
                'Actual imported bone tracks differ from the declared source motion')
        for key in ('enable_root_motion', 'force_root_lock', 'use_normalized_root_motion_scale', 'loop', 'rate_scale'):
            asset.set_editor_property(key, settings[key])
        asset.set_editor_property('root_motion_root_lock', enum(unreal.RootMotionRootLock, settings['root_motion_root_lock']))
        duration = asset.get_editor_property('sequence_length')
        frames = asset.get_editor_property('number_of_sampled_frames')
        keys = asset.get_editor_property('number_of_sampled_keys')
        require(math.isfinite(duration) and duration >= 0 and frames >= 0 and keys > 0,
                'Imported animation has no actual finite sampled source data')
        evidence = {'skeleton': skeleton.get_path_name(), 'bone_tracks': tracks,
                    'duration_seconds': duration, 'sampled_frames': frames, 'sampled_keys': keys}
    android = android_resource(asset, row, expected) if 'android' in row else None
    if conversion and kind in ('StaticMesh', 'SkeletalMesh'):
        slots = asset.get_editor_property('static_materials' if kind == 'StaticMesh' else 'materials')
        evidence['original_material_slots'] = [str(slot.get_editor_property('imported_material_slot_name'))
                                               for slot in slots]
    verify_converted_output(conversion, evidence)
    dirty_after = {package.get_path_name() for package in unreal.EditorLoadingAndSavingUtils.get_dirty_content_packages()}
    require((dirty_after - dirty_before) <= {path.split('.')[0] for path in declared},
            'Import attempted to change a pre-existing native dependency; preserve the failed workspace')
    # Save the real newly imported Skeleton before its dependent mesh. Existing
    # rigs and physics assets are never saved or silently extended by this job.
    companion_outputs = []
    for companion, path, output_kind in companions:
        mark_origin(companion)
        require(unreal.EditorAssetLibrary.save_loaded_asset(companion, only_if_is_dirty=False), 'Imported skeleton could not be saved')
        filename = project.parent / 'Content' / (path.split('.')[0].removeprefix('/Game/') + '.uasset')
        require(filename.is_file() and not filename.is_symlink(), 'Actual imported skeleton source is unavailable')
        companion_outputs.append(dict(file_pin(filename), asset=path, kind=output_kind,
                                      source=row['source'], settings=settings))
    mark_origin(asset)
    require(unreal.EditorAssetLibrary.save_loaded_asset(asset, only_if_is_dirty=False), 'Native imported asset could not be saved')
    require(digest(source) == row['source']['sha256'], 'Source changed during native import')
    output = project.parent / 'Content' / (package.removeprefix('/Game/') + '.uasset')
    require(output.is_file() and not output.is_symlink(), 'Actual imported native source package is unavailable')
    result = dict(file_pin(output), asset=expected, kind=kind, source=row['source'], settings=settings)
    if android is not None:
        require(unreal.EditorAssetLibrary.get_metadata_tag(asset, 'NoWorld.AndroidProfileSHA256') ==
                android['request_sha256'], 'Android production identity was lost')
        if kind == 'SkeletalMesh':
            require(asset.get_editor_property('skeleton') == skeleton,
                    'Native mesh processing changed the source skeleton')
        result['android'] = row['android']
        result['android_observation'] = android_resource(asset, row, expected, android)
    if evidence:
        result['native_evidence'] = evidence
    if conversion:
        for item in [result] + companion_outputs:
            item['conversion'] = row['conversion']
    return [result] + companion_outputs


def main():
    plan_path = Path(os.environ['NOWORLD_ASSET_IMPORT_PLAN']).resolve(strict=True)
    receipt = Path(os.environ['NOWORLD_ASSET_IMPORT_RECEIPT']).absolute()
    project = Path(os.environ['NOWORLD_ASSET_IMPORT_PROJECT']).resolve(strict=True)
    require(not receipt.exists() and not receipt.is_symlink(), 'Cannot replace an import receipt')
    require(unreal.SystemLibrary.get_engine_version().startswith('5.8.'), 'The NoWorld 5.8 native producer is required')
    stamp = os.environ['NOWORLD_ASSET_IMPORT_PLAN_SHA256']
    require(re.fullmatch('[0-9a-f]{64}', stamp), 'Missing authorized import plan digest')
    plan = read(plan_path, stamp)
    require(plan.get('schema') == 'noworld.native-asset-import/1' and
            re.fullmatch(r'/Game/NoWorld/Packages/[A-Za-z0-9_]+(?:/[A-Za-z0-9_]+)+', plan['output_root']),
            'Invalid actual native import plan')
    validate_android_plan(plan)
    sources = {}
    for row in plan['sources']:
        path = Path(row['path'])
        require(path.is_absolute() and path.resolve(strict=True) == path and row['path'] not in sources and
                re.fullmatch('[0-9a-f]{64}', row['sha256']) and digest(path) == row['sha256'],
                'Original native source provenance is not exact')
        sources[row['path']] = row['sha256']
    scope = plan['output_root']
    with claim_authorized_worker(project, scope, os.environ.get('NOWORLD_NATIVE_WORKER_TOKEN')):
        require(digest(plan_path) == stamp, 'Import plan changed before worker ownership')
        require(not receipt.exists() and not receipt.is_symlink() and receipt.parent.resolve() == receipt.parent,
                'Cannot replace or redirect an import receipt')
        root = project.parent / 'Content' / scope.removeprefix('/Game/')
        require(root.resolve() == root and (not root.exists() or not any(root.rglob('*'))) and
                not unreal.EditorAssetLibrary.list_assets(scope, recursive=True, include_folder=False),
                'Actual import subtree is already occupied')
        names = [name.casefold() for row in plan['assets'] for name, _ in declared_outputs(row)]
        require(names and len(set(names)) == len(names), 'Import outputs must be unique')
        outputs, produced = [], {}
        for row in plan['assets']:
            for output in import_one(row, scope, project, sources, produced):
                outputs.append(output)
                produced[output['path']] = output['sha256']
        expected_assets = {row['asset'] for row in outputs}
        require(set(unreal.EditorAssetLibrary.list_assets(scope, recursive=True, include_folder=False)) == expected_assets,
                'Native import introduced undeclared objects')
        packages = {Path(row['path']) for row in outputs}
        sidecars = []
        for path in sorted(root.rglob('*')):
            require(not path.is_symlink(), 'Native import output cannot be a symlink')
            if not path.is_file() or path in packages:
                continue
            stem = path.with_suffix('')
            if path.name.endswith('.m.ubulk'):
                stem = stem.with_suffix('')
            require(path.suffix in ('.uexp', '.ubulk', '.uptnl') and stem.with_suffix('.uasset') in packages,
                    'Native importer wrote an undeclared package or sidecar')
            sidecars.append(file_pin(path))
        require(digest(plan_path) == stamp and all(digest(Path(path)) == pin for path, pin in sources.items()),
                'Pinned import inputs changed during materialization')
        data = {'schema': 'noworld.native-asset-import-receipt/1', 'plan_sha256': stamp,
                'package_id': plan['package_id'], 'version': plan['version'], 'project': str(project),
                'sources': plan['sources'], 'outputs': outputs,
                'source_package_inputs': [file_pin(path) for path in sorted(packages)],
                'source_native_sidecar_inputs': sidecars, 'cooked': False, 'installed': False}
        temporary = receipt.with_suffix(receipt.suffix + '.' + uuid.uuid4().hex + '.tmp')
        try:
            with temporary.open('xb') as stream:
                stream.write((json.dumps(data, ensure_ascii=False, indent=2, allow_nan=False) + '\n').encode('utf-8'))
                stream.flush()
                os.fsync(stream.fileno())
            os.link(temporary, receipt)
        finally:
            temporary.unlink(missing_ok=True)
        unreal.log('NOWORLD_NATIVE_ASSET_IMPORT_PRODUCED=' + str(receipt))


main()
