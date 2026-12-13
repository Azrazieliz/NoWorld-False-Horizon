# Native source asset production — Campaigns 04 and 05

## Connected production path

The existing independent native collection producer now accepts an optional `asset_import` stage on a package that already has `definition_compilation`. It uses the same pinned Unreal 5.8 Editor, existing compiled OfflineGame module, isolated source project, owning package revision, dependency order and final collection cooker. It does not create another runtime, asset registry, package installer or content authority.

The new source adapter imports actual byte-pinned Texture2D image files, SoundWave WAV files and StaticMesh FBX files into a declared child directory of the collection's existing `/Game/NoWorld/Packages/...` root. The imported objects are saved as actual native source packages. Their exact files and native sidecars enter the existing native definition plan's source set and the existing cook input set. Native definitions reference those exact object paths, and the original compiler captures the real asset graph for the complete owning root before the existing independent cooker runs.

This program is production source implementation. No Editor, import, native compile, build, cook, installation or physical qualification was executed for this checkpoint.

## Inputs and operations

`Scripts/production/content_validation/scripts/import_native_assets.py` launches the actual pinned existing Editor with `native/import_source_assets.py`. It requires the exact project, compiled module and Editor manifest hashes. It does not build a missing module. The Editor worker uses the actual Unreal `AssetImportTask`, TextureFactory, SoundFactory and FbxFactory APIs. It requires the returned object and class to match the requested destination exactly; an Interchange configuration that renames the result is an explicit production failure, not silently accepted output.

The collection recipe's optional `asset_import` object contains `plan` with absolute `path` and lowercase `sha256`, and an optional positive `timeout_seconds`. The source plan contains:

- `schema`: `noworld.native-asset-import/1`.
- The exact owning `package_id` and positive integer `version`.
- `output_root`: an isolated child of the owning native definition root.
- `sources`: unique absolute file paths and their actual SHA256 values. These include the raw source files and existing material source packages.
- `assets`: each requested `kind`, unique `relative_path`, source `{path, sha256}`, and explicit `settings`.

Supported settings are specific to actual conversions:

| Kind | Actual input | Required settings |
| --- | --- | --- |
| Texture2D | PNG, TGA, JPEG, BMP or EXR | `srgb`, `compression_settings`, `lod_group`, `mip_gen_settings`; enum values are actual Unreal enum member names |
| SoundWave | WAV | `looping`, finite nonnegative `volume`, finite positive `pitch`; no synthetic SoundCue is created |
| StaticMesh | FBX | `translation_cm` `[x,y,z]`, `rotation_degrees` `[pitch,yaw,roll]`, `uniform_scale`, `combine_meshes`, `generate_lightmap_uvs`, `import_mesh_lods`, `normal_import_method`, `transform_vertex_to_absolute`, `one_convex_hull_per_ucx`, ordered `material_slots` |

Each mesh material slot must name an actual existing MaterialInterface object with a pinned source package. The resulting mesh's actual slot count must match. Material/texture auto-import, automatic collision generation and Nanite enablement are disabled in this adapter. Existing source collision can be imported by the FBX factory. This provides no invented collision model or material interpretation. One FBX job must produce exactly one declared mesh; a multi-object source requires an explicit combination choice or separate source jobs.

Importing a WAV does not prove a spoken transcript, identity, phoneme alignment, language or voice performance. Those remain independently sourced inputs to the native presentation definitions. Importing mesh geometry does not establish a character rig, anatomical knowledge, physically valid morphology or animation competence. Existing real character, Koikatsu/Blender and shared-motion adapters remain available; this adapter does not pretend to replace them.

## Actual material construction and ordered dependencies

The same native producer also admits MaterialInstanceConstant construction. Its
raw source is a byte-pinned JSON file with schema
noworld.material-instance/1, an exact existing parent MaterialInterface object
path, and scalars, vectors and textures maps. The import row's settings object is
empty because the actual construction source owns these parameters. Vectors are
four linear components; scalar/vector values must fit native finite floats.

The producer queries the actual parent's parameter names, rejects unknown or
case-duplicate names, and requires each native scalar/vector/texture assignment
to succeed. It creates a real MaterialInstanceConstant, updates it through the
native material API and saves the real package. This covers global parameter
overrides; static-switch/layer topology and new master shader graphs still need
their own real production adapter.

Asset rows execute in explicit source order. A material can consume an actual
texture saved by an earlier row; a mesh can bind an actual material saved by an
earlier row. The dependency must match that exact job's just-recorded package
hash or an original pinned native source. Arbitrary pre-existing, unpinned
objects do not become inputs because they happen to resolve in the Editor.
Forward references and cycles require a properly ordered source plan.

This closes the texture → material instance → mesh conversion link without
inventing a master shader, texture or mesh. It does not evaluate artistic quality,
infer physically meaningful values, or replace a missing creative intelligence.
The [MaterialEditingLibrary API](https://dev.epicgames.com/documentation/en-us/unreal-engine/python-api/class/MaterialEditingLibrary)
is the actual native parameter producer.

## Recovery and evidence

The worker claims the same owning-package lock as native definition compilation, rejects existing unreceipted output, never replaces an existing native object, and publishes a new immutable completion receipt only after every requested asset has been saved. The receipt contains exact source-to-object mappings, settings, package hashes, byte lengths and actual sidecars. The complete isolated subtree must match that receipt during recovery. Source files are rechecked after import; input provenance is retained in the resolved native plan.

The Editor command, runner hash and exact host inputs are retained separately. A completed retry uses matching actual outputs; an interrupted import with partial files requires a clean isolated source workspace. The producer preserves the partial files for diagnosis instead of deleting evidence or treating them as completion. Collection production carries the import receipt and provenance into its existing immutable evidence inputs.

No individual character, World, plot, recording, texture or mesh was manually produced. Production still requires real source assets, the authentic Editor installation with its import factories, the existing compatible OfflineGame binary and the established cooker prerequisites. Learned creative production and acquired Asterion competence remain separate responsibilities.

Primary API references: [AssetImportTask](https://dev.epicgames.com/documentation/unreal-engine/API/Editor/UnrealEd/UAssetImportTask?application_version=5.8), [EditorAssetLibrary](https://dev.epicgames.com/documentation/en-us/unreal-engine/python-api/class/EditorAssetLibrary), [StaticMesh](https://dev.epicgames.com/documentation/en-us/unreal-engine/python-api/class/StaticMesh), [SoundFactory](https://dev.epicgames.com/documentation/en-us/unreal-engine/python-api/class/SoundFactory).

## Campaign 05: original skeletal and animation source conversion

The same collection pipeline now imports actual `SkeletalMesh` and `AnimSequence`
FBX sources. This materializes supplied geometry, skin weights, skeletons, morph
targets and animation samples. It does not invent anatomy or motion, retarget an
incompatible rig, or establish creative competence. The existing generic native
definition compiler can bind these assets to embodiment and shared motion.

Both kinds require `translation_cm`, `rotation_degrees`, positive `uniform_scale`,
explicit `convert_scene`, `convert_scene_unit`, `force_front_x_axis`, and
`coordinate_system_policy` (`KEEP_XYZ_AXES`, `MATCH_UP_AXIS` or
`MATCH_UP_FORWARD_AXES`). `native/native_asset_contract.py` is shared by the
planner and Editor worker; its hash is retained alongside the producer/worker
hashes. The planner validates complete settings before starting the Editor.

### SkeletalMesh settings

Additional fields: `skeleton`, `physics_asset`, `normal_import_method`,
`normal_generation_method`, `import_mesh_lods`, `preserve_smoothing_groups`,
`import_meshes_in_bone_hierarchy`, `import_morph_targets`,
`expected_morph_targets`, `material_slots`, `use_t0_as_ref_pose` and
`keep_sections_separate`. Switches are real booleans; normal settings name actual
Unreal enum members. Material slots name pinned or earlier-produced
MaterialInterface assets in FBX order. `physics_asset` is null or an exact pinned
or earlier-produced PhysicsAsset; automatic physics construction is disabled.

`skeleton` has exactly one of two forms:

- `{"existing":"/Game/Path/Rig.Rig"}` uses that exact pinned or earlier-produced
  Skeleton. It may not be modified or extended implicitly.
- `{"create":"Characters/Body_Skeleton"}` declares the real companion output
  when the row's `relative_path` is `Characters/Body`. The name must be the actual
  adjacent FBX output, `<relative_path>_Skeleton`. No empty Skeleton is synthesized.

The importer reads geometry, skinning and weights together. It verifies the
actual skeleton/physics binding, material-slot count and exact morph names, then
saves an explicitly new original Skeleton before its dependent mesh. The
companion participates in declared-output collision checks, hashes, sidecar
inventory and recovery. Later animation rows may consume its exact object path.

### AnimSequence settings

Additional fields: `skeleton`, `animation_length`, `frame_range`, `sample_rate`,
`preserve_local_transform`, `import_custom_attribute`, `remove_redundant_keys`,
`import_bone_tracks`, `expected_bone_tracks`, `enable_root_motion`,
`force_root_lock`, `root_motion_root_lock`, `use_normalized_root_motion_scale`,
`loop`, positive `rate_scale`, `snap_to_closest_frame_boundary` and
`import_meshes_in_bone_hierarchy`.

`skeleton` identifies an actual Skeleton. Range policy is
`FBXALIT_EXPORTED_TIME`, `FBXALIT_ANIMATED_KEY` or `FBXALIT_SET_RANGE`;
`frame_range` has two ordered nonnegative source frame integers, or `[0,0]` when
unused. `sample_rate` is a nonnegative integer: zero selects native source-rate
calculation; positive values explicitly request resampling. The implicit 30 FPS
override is disabled. Root locking uses `REF_POSE`, `ANIM_FIRST_FRAME` or `ZERO`.

Actual skeleton identity, exact bone-track names, finite duration, sampled-frame
and sampled-key counts enter the receipt. Root-motion/loop/rate choices are
retained. These measure imported data; they do not certify motion quality.
General curve metadata is not added to an existing Skeleton. Any attempt to dirty
a pre-existing native dependency fails before saving the new asset. Additional
undeclared meshes, clips, materials, Skeletons or physics packages fail the exact
output inventory. Partial work remains available for diagnosis.

One animation row expects one real clip; multiple takes require separately
exported source clips. Source-revision replacement, arbitrary retargeting,
physics synthesis and AnimationBlueprint/Control Rig generation remain distinct
production capabilities. No Editor invocation, FBX import or device motion
qualification was run in this implementation turn.

Primary Unreal 5.8 contracts:
[FbxSkeletalMeshImportData](https://dev.epicgames.com/documentation/en-us/unreal-engine/python-api/class/FbxSkeletalMeshImportData),
[FbxAnimSequenceImportData](https://dev.epicgames.com/documentation/en-us/unreal-engine/python-api/class/FbxAnimSequenceImportData),
[SkeletalMesh](https://dev.epicgames.com/documentation/en-us/unreal-engine/python-api/class/SkeletalMesh),
[AnimSequence](https://dev.epicgames.com/documentation/en-us/unreal-engine/python-api/class/AnimSequence),
[CoordinateSystemPolicy](https://dev.epicgames.com/documentation/en-us/unreal-engine/python-api/class/CoordinateSystemPolicy),
[EditorLoadingAndSavingUtils](https://dev.epicgames.com/documentation/en-us/unreal-engine/python-api/class/EditorLoadingAndSavingUtils).
