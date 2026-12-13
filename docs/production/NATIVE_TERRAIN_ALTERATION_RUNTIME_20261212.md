# Native procedural terrain and persistent surface alteration

## Delivered source implementation

The existing canonical `world_construction` path now accepts actual native surface topology on each reusable archetype. The existing deterministic placement, canonical Location identities, source revision pins, streaming frames and geographic instance consumers remain the construction authority. A surface is an alternative to an imported static mesh on that archetype, not a second representation claiming the same geometry.

`FOGWorldSurfaceDefinition` supports two forms:

- A height field with explicit rows, columns, spacing and either exact row-major local heights or an authored elevation program. The program combines deterministic source-defined height bands with continuous elevation paths. Every procedural tile samples the same construction seed and root-coordinate domain; root elevation is converted into local geometry so translated or scaled aligned tiles retain common boundary heights. Tilted procedural tiles are rejected; exact local samples and indexed geometry can express tilted surfaces.
- Original indexed vertices, triangle topology and UVs for caves, overhangs, interiors and other non-height-field surfaces. These are native triangles, not descriptive claims that an imported mesh exists.

Both forms use actual source materials. Source face assignments and authored elevation/slope material ranges choose material sections. Geometry is partitioned into native sections with original face mappings. Mathematical interpolation and operational partition sizes do not define gameplay power, damage, resource yields, World size or population limits.

The native construction adapter creates `UOGWorldSurfaceComponent` instances as part of normal construction realization. Pure geometry and deformation execute on a cancellable worker with copied value data. Materials are retained while each native procedural section is prepared on the game thread. Staged sections remain hidden, non-colliding and unavailable to navigation until the complete current surface can publish. Native hit resolution returns the real constructed Location and, when the engine provides a face index, the original source triangle. No contact or traversal success is fabricated.

## Persistent destruction and reconstruction

`UOGWorldSurfaceAlterationDefinition` is a reusable `world_surface_alteration` definition. It names its actual construction definition, compatible archetypes, permitted canonical cause types, eligibility predicate and executable geometric patches. The strategic effect with the same name resolves `definition_id`, `construction_id` and `location_id` through the existing canonical effect context; its request identity and cause come from the already executing strategic operation.

Patches can displace vertices, restore original geometry, remove source faces or restore removed faces. Ellipsoidal masks use original source positions and centroids so later alterations still refer to stable geography. Smooth displacement is optional. Retained degenerate or nonfinite faces are rejected. Restoration is a new causal operation; it preserves earlier destruction history.

`FOGWorldSurfaceService::Alter` requires the existing canonical transaction, actual actor, compatible installed source, current exact geometry revision and source-authorized cause. It reconstructs the existing surface and rejects an operation with no geometric consequence. A successful operation atomically writes an immutable `world.surface_altered` event, the idempotent request record, the current surface revision marker and the Location geometry revision. Coordinates use round-trip exact strings rather than lossy JSON integer or float conversions.

Recovery follows the immutable predecessor chain, verifies its original construction receipt, exact revision/tick ordering, actual cause events and request identities, then replays the source patches. The source construction revision must still match the original provenance. A newer construction definition cannot silently reinterpret an existing World.

The construction runtime refreshes changed surfaces without reconstructing the canonical Locations, controlled bodies or unrelated meshes. It builds a full replacement and publishes native geometry, collision profile and navigation participation together. Removed faces remain absent after reconstruction from canonical history. While a replacement is pending, canonical placement/contact resolution for that Location is staged and the previous physical mesh is retained until the swap.

## Integration and source ownership

- `Source/OfflineGame/Public/World/OGWorldSurface.h` and `Private/World/OGWorldSurface.cpp`: reusable source contracts, pure construction/deformation/partition machinery and definition validation.
- `Private/World/OGWorldSurfaceService.cpp`: canonical alteration and ordered recovery.
- `Public/World/OGWorldSurfaceComponent.h` and `Private/World/OGWorldSurfaceComponent.cpp`: asynchronous native residency and publication.
- Existing `OGWorldConstruction` definition/component files: source validation, automatic surface realization, geometry revision reconciliation and native hit routing.
- Existing `OGWorldStrategicEffects.cpp` and `OGWorldDirectorExecution.cpp`: effect execution, validation and source dependency registration.

The existing ProceduralMesh plugin/module is used. No additional engine plugin, recreated motion bank, individual World artwork or Luminous content was authored. Actual installed materials and source geometry remain required; absence produces an unavailable source state rather than a placeholder-success receipt.

## Material remaining boundaries

This is source implementation, not evidence of an Unreal build, successful collision cook, baked navigation, device execution or frame-time measurement. Tests, static preflight, builds, cook/package/device qualification and exhaustive review were not run in this Pro implementation slice.

Section preparation is bounded by an operational section/time budget, but a single engine registration or synchronous collision cook is indivisible and needs independent physical qualification. History recovery currently replays the complete ordered alteration chain; compacted geometry checkpoints and a global construction work scheduler remain useful scale work. Surface replacement keeps old collision until publication; full movement/contact behavior during this transition requires native qualification.

This implementation provides height fields and explicit surface topology rather than a volumetric voxel excavation solver. Elevation paths can shape channels or routes but do not claim physical water, hydrology, ownership or economic meaning. Resource release, casualties, travel legality, ecological/civilization consequences, reconstruction costs and timing must come from the existing explicit causal systems, not from inference that a triangle moved. Production Worlds still need their own coherent source programs and installed artistic materials; this slice supplies the reusable physical constructor and persistent alteration consumer without manually authoring an individual World.
