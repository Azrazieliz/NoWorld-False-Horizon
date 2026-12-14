"""Offline Blender worker selected by the authorized native producer.

Receives only a local, self-contained view of the selected take. No Blender
file, add-on or script is loaded from the production asset itself.
"""
import hashlib
import json
import math
from pathlib import Path
import sys

import bpy


def require(value, message):
    if not value:
        raise ValueError(message)


def digest(path):
    result = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b''):
            result.update(chunk)
    return result.hexdigest()


def take(rig, selected, report):
    # The producer gave the importer exactly one source take. Some Blender
    # versions leave the selected action in a muted NLA track, others expose
    # the active action; require a unique concrete action in either case.
    animation = rig.animation_data
    require(animation, 'No original skeletal animation was imported')
    actions = {}

    def include(owner):
        if owner.action:
            key = owner.action.as_pointer(), getattr(owner, 'action_slot_handle', None)
            actions[key] = owner.action, getattr(owner, 'action_slot', None)

    include(animation)
    for track in animation.nla_tracks:
        for strip in track.strips:
            include(strip)
    require(len(actions) == 1, 'Expected one unambiguous original rig take')
    action, slot = next(iter(actions.values()))
    animation.use_nla = False
    animation.action = action
    if slot is not None:
        animation.action_slot = slot
    first, last = action.frame_range
    require(math.isclose(first, 0, abs_tol=0.0001) and
            math.isclose(last, selected['last_frame'], rel_tol=0, abs_tol=max(0.0001, abs(last) * 2 ** -23)),
            'Imported action does not match the selected source duration')
    scene = bpy.context.scene
    scene.frame_start = 0
    scene.frame_end = selected['last_frame']
    require(scene.frame_start == 0 and scene.frame_end == selected['last_frame'] and
            scene.render.fps == selected['fps'] and scene.render.fps_base == 1.0,
            'Local scene cannot preserve the original frame clock')
    scene.frame_set(0)
    report.update(clip=selected['clip'], action=action.name, first_frame=scene.frame_start,
                  last_frame=scene.frame_end, fps=scene.render.fps)


def main():
    job_name, expected = sys.argv[sys.argv.index('--') + 1:]
    raw = Path(job_name).read_bytes()
    require(hashlib.sha256(raw).hexdigest() == expected, 'Conversion job changed')
    job = json.loads(raw.decode('utf-8'))
    root = Path(job_name).resolve(strict=True).parent
    original, output, receipt = (Path(job[key]) for key in ('input', 'output', 'report'))
    require(job.get('schema') == 'noworld.local-glb-selection/1' and
            digest(Path(__file__).resolve()) == job['runner_sha256'] and
            original == root / 'selected.glb' and output == root / 'ready' / 'selected.fbx' and
            receipt == root / 'converted.json' and all(path.resolve() == path for path in (original, output, receipt))
            and not output.exists() and not receipt.exists() and digest(original) == job['view_sha256'],
            'The private converter request, selected source or output location changed')
    selected, kind = job['selected'], job['asset_class']
    require(kind in ('StaticMesh', 'SkeletalMesh', 'AnimSequence'), 'Unknown native geometry consumer')
    require('FINISHED' in bpy.ops.wm.read_factory_settings(use_empty=True), 'Cannot isolate the import scene')
    animation = kind == 'AnimSequence'
    if animation:
        bpy.context.scene.render.fps = selected['fps']
        bpy.context.scene.render.fps_base = 1.0
    require('FINISHED' in bpy.ops.import_scene.gltf(filepath=str(original), merge_vertices=False),
            'Retained GLB conversion failed')
    mesh = bpy.context.scene.objects.get(selected['node'])
    require(mesh is not None and mesh.type == 'MESH', 'The selected mesh node did not survive import')
    rig = mesh.find_armature()
    require((rig is None) == (kind == 'StaticMesh'), 'The imported mesh lost or gained a rig')
    keys = mesh.data.shape_keys
    morphs = [key.name for key in list(keys.key_blocks)[1:]] if keys else []
    materials = [slot.material.name if slot.material else None for slot in mesh.material_slots]
    bones = [bone.name for bone in rig.data.bones] if rig else []
    mesh.data.calc_loop_triangles()
    report = {'schema': 'noworld.local-glb-fbx/1', 'source_sha256': job['original_sha256'],
              'view_sha256': job['view_sha256'], 'runner_sha256': job['runner_sha256'],
              'blender': bpy.app.version_string, 'asset_class': kind, 'node': mesh.name, 'bones': bones,
              'morphs': morphs, 'materials': materials, 'vertices': len(mesh.data.vertices),
              'triangles': len(mesh.data.loop_triangles)}
    require(morphs == selected['morphs'] and sorted(bones) == sorted(selected['bones']) and
            materials == selected['materials'] and report['triangles'] == selected['triangles'] and
            0 < report['vertices'] <= selected['vertex_capacity'],
            'The original rig, material slots, topology or named targets changed')
    if animation:
        take(rig, selected, report)
    for obj in bpy.context.scene.objects:
        obj.select_set(False)
    chosen = [rig] if animation else ([mesh, rig] if rig else [mesh])
    for obj in chosen:
        obj.select_set(True)
    bpy.context.view_layer.objects.active = chosen[0]
    require(set(bpy.context.selected_objects) == set(chosen), 'The FBX selection is not exact')
    status = bpy.ops.export_scene.fbx(
        filepath=str(output), use_selection=True, axis_forward='-Z', axis_up='Y',
        object_types={obj.type for obj in chosen}, use_mesh_modifiers=False, add_leaf_bones=False,
        bake_anim=animation, bake_anim_use_all_actions=False, bake_anim_use_nla_strips=False,
        bake_anim_use_all_bones=True, bake_anim_step=1.0, bake_anim_force_startend_keying=True,
        bake_anim_simplify_factor=0.0, path_mode='STRIP', embed_textures=False, apply_unit_scale=True,
        use_custom_props=False)
    require('FINISHED' in status and output.is_file() and not output.is_symlink() and
            output.stat().st_size > 23 and digest(original) == job['view_sha256'],
            'No complete binary FBX output for the original selection')
    report['fbx_sha256'] = digest(output)
    with receipt.open('x', encoding='utf-8') as stream:
        json.dump(report, stream, sort_keys=True, allow_nan=False)


if __name__ == '__main__':
    main()
