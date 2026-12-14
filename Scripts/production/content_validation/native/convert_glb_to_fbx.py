"""Offline Blender worker selected by the authorized native producer.

Receives only a local, self-contained view of the selected take. No Blender
file, add-on or script is loaded from the production asset itself.
"""
import hashlib
import json
import math
from pathlib import Path
import struct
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


def inspect_hull(obj, source):
    """Prove the source itself is a closed convex shell. Never replace a
    concave mesh with a generated hull or silently weld coincident vertices.
    """
    require(obj is not None and obj.type == 'MESH' and obj.name == source['node'] and
            not obj.modifiers and not obj.constraints and not obj.data.shape_keys and
            not obj.material_slots and not obj.find_armature() and
            len(obj.data.vertices) == source['vertices'] and len(obj.data.polygons) == source['triangles'],
            'An original convex proxy changed during geometry import')
    world = [float(value) for row in obj.matrix_world for value in row]
    determinant = obj.matrix_world.to_3x3().determinant()
    require(all(math.isfinite(value) for value in world) and math.isfinite(determinant) and determinant != 0,
            'A collision transform has no finite three-dimensional volume')
    # Blender stores positions as float32. An exact common denominator of
    # 2**149 makes all orientation predicates integer operations, including
    # very thin triangles. No mesh-relative epsilon guesses topology.
    digest_state = hashlib.sha256()
    points = []
    for vertex in obj.data.vertices:
        xyz = tuple(float(n) for n in vertex.co)
        require(all(math.isfinite(n) for n in xyz), 'Nonfinite collision coordinate')
        digest_state.update(struct.pack('<fff', *xyz))
        points.append(tuple(int(math.ldexp(n, 149)) for n in xyz))
    require(len(set(points)) == len(points) and len(obj.data.polygons) == 2 * len(points) - 4,
            'Expected one indexed convex shell without coincident vertex aliases')
    edges = set()
    neighbors = [set() for _ in points]
    planes = set()
    for face in obj.data.polygons:
        require(len(face.vertices) == 3, 'Only original UCX triangles may be exported')
        i, j, k = face.vertices
        digest_state.update(struct.pack('<III', i, j, k))
        for u, v in ((i, j), (j, k), (k, i)):
            require(u != v and (u, v) not in edges, 'Collision shell has repeated or nonmanifold edges')
            edges.add((u, v))
            neighbors[u].add(v)
        a, b, c = points[i], points[j], points[k]
        x, y, z = (r - s for r, s in zip(b, a))
        p, q, r = (t - s for t, s in zip(c, a))
        nx, ny, nz = y*r - z*q, z*p - x*r, x*q - y*p
        scale = math.gcd(nx, ny, nz)
        require(scale > 0, 'Collision shell has a collapsed source face')
        nx, ny, nz = nx // scale, ny // scale, nz // scale
        planes.add((nx, ny, nz, nx*a[0] + ny*a[1] + nz*a[2]))
    require(all((v, u) in edges for u, v in edges), 'Collision shell is open or inconsistently wound')
    seen, pending = {0}, [0]
    while pending:
        for v in neighbors[pending.pop()]:
            if v not in seen:
                seen.add(v)
                pending.append(v)
    require(len(seen) == len(points), 'A UCX name may not join disjoint collision surfaces')
    # Each distinct face plane must support every vertex on the same side.
    # This producer-only step runs inside the explicitly timed worker.
    side = None
    for nx, ny, nz, distance in planes:
        volume = False
        for x, y, z in points:
            gap = nx*x + ny*y + nz*z - distance
            if gap:
                volume = True
                if side is None:
                    side = gap > 0
                require(side == (gap > 0), 'A concave source needs separate original convex proxies')
        require(volume, 'The original proxy is planar')
    return {'node': obj.name, 'vertices': len(points), 'triangles': len(obj.data.polygons),
            'topology_sha256': digest_state.hexdigest(), 'closed_convex': True, 'world': world}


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
    if 'collision_hulls' in selected:
        require(kind == 'StaticMesh', 'Static collision cannot be attached to a rig or animation')
        report['collision_hulls'] = []
        bpy.context.view_layer.update()
        for shape in selected['collision_hulls']:
            proxy = bpy.context.scene.objects.get(shape['node'])
            report['collision_hulls'].append(inspect_hull(proxy, shape))
            chosen.append(proxy)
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
