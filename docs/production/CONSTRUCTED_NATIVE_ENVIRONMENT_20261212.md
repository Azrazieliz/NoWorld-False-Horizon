# Constructed native environment integration — 2026-12-12

## Delivered source behavior

`UOGWorldConstructionComponent` now implements the shared native environment and
World entry interfaces. A constructed region can supply the actual character's
ground and water queries from its installed source geometry without a
World-specific generator, actor subclass, fixture floor or reconstructed body.

The reusable construction definition contains an explicit `Environment` domain.
Its enabled bounds are finite parent-Location coordinates. Its ground trace
distances are positive physical World centimeters. These values describe that
source's query domain; they impose no global size, altitude or traversal limit.
`bProvidesWorldEntry` is an explicit opt-in. A semantic construction or a local
building does not acquire full World entry readiness merely by existing.

Admission requires the actual committed construction identity and receipt, its
retained original source, the current game-core/store generation, and its actual
registered parent Location frame. Published readiness additionally requires all
current native frames, meshes and procedural surfaces. A pending canonical
refresh, a staged replacement, an unavailable source, a released runtime or a
semantic-only plan cannot report native environment readiness.

Ground queries trace the currently published native mesh and procedural surface
collision. They exclude explicitly declared water surfaces, retain the genuine
native hit/component/face/instance identity, and resolve it through the existing
construction-to-canonical-Location mapping. A source coverage box never serves
as collision geometry. `UOGWorldSurfaceComponent::TracePublishedSurface` permits
these queries only after the actual surface and Location are published together.
The surface adapter now has the explicit Location-frame friendship required by
that staged publication path.

Water is opt-in per archetype through `bWaterSurface` and an explicit positive
`WaterDepthCentimeters`. Its footprint, height, holes and removed faces come from
actual current native collision, including persisted surface alterations. The
declared depth is measured vertically below that real surface in physical World
centimeters. An upward facing hit and a valid canonical Location are required.
Static-mesh instances are queried through their actual individual physics bodies
and native instance IDs so one nearest group hit cannot hide a different
overlapping water body. Distinct overlapping returned canonical water bodies
remain unavailable instead of depending on iteration order. Native query
collision must actually be enabled by the installed collision profile.

The shared environment lookup now returns the exact interface-owning `UObject`
and visits registered actor components as well as actors. It retains managed
package admission checks and refuses ambiguous overlapping providers. The
shared character's existing swimming, generated-ground snap and actual
last-safe-ground recovery call this component-aware lookup. While an admitted
surface is being replaced, the swimming bridge does not treat temporarily
withdrawn water queries as proof that the water vanished. It continues to use
the existing actual swimming capability, movement mode and cancellation path.
The older actor-returning lookup remains available to callers needing the owner;
interface consumers use `FindEnvironmentProvider`.

No recovery coordinate is fabricated. This construction adapter returns no new
recovery point; the existing actual last-safe-body path remains the available
recovery source. The change does not add checkpoints, respawn rules, an authored
individual World or an artistic water asset.

## Source integration

The same native `world_construction` definition import path accepts the reflected
environment and water fields. The operational height-field output already
matches `FOGWorldSurfaceDefinition`; production can include it in a reusable
archetype and supply its genuine environment domain, actual materials and
collision profile. Constructing the canonical geography and publishing its
native component remain necessary. A pure geometry result or an uncommitted
definition does not become an admitted World.

An enabled source must state its domain and query distances explicitly. A water
archetype must have a genuine native mesh or native surface topology, an enabled
environment, an actual source collision profile and positive physical depth.
Invalid or unused water depth is rejected. Source settings cannot override the
canonical construction receipt, source residency, current alteration revision,
real native hit identity, or the character's existing traversal capability.

## Material boundaries and follow-through

This checkpoint is source implementation. No tests, builds, cook, CI, Unreal
execution, device runs or physical qualification were performed by this
implementation workstream. Independent Extra High/Dot conversations retain
those responsibilities.

This is a geometry-backed static water-volume query adapter, not a fluid-flow,
buoyancy, wave, current, precipitation, erosion or food-web solver. It creates no
water resources, damage, ecological consequences or automatic balancing values.
Those effects still require their actual canonical causal systems. Vertical
water depth is source-declared; underground or stacked bodies require
unambiguous actual native surfaces and coverage. The water query considers the
uppermost native hit within each single canonical procedural body, so one
Location is not a representation for multiple independently layered fluids.

Water instances use exact per-body collision queries. Large regions still need
independent physical workload qualification; this change claims no measured
query cost or device performance. Native collision profiles, complex mesh
collision, procedural face IDs, instance body IDs, swimming physics and motion
at surface replacement boundaries require qualification on the actual Unreal
target. The shared character's pre-existing entry/exit thresholds and ground
snap policy were not rebalanced.

Managed streamed package readiness now also requires every expressly
entry-owning construction in the actual loaded level to be registered and have
published current native geometry. The level composition's
`bRequiredForWorldEntry` flag establishes that requirement before source loading;
the actual retained source must independently opt in with
`Environment.bProvidesWorldEntry`. A known source that expressly owns entry also
participates in the gate. Existing actor-based packages without required
construction providers retain their entry behavior. Loading status continues
until those actual surfaces are ready. An admitted visible environment remains
discoverable during reconstruction so its streaming state is retained rather
than falling through to an unrelated fallback floor. Level composition must
declare required constructions up front; a component added later cannot
retroactively gate an earlier entry.

## Native API grounding

The implementation uses the documented component line-trace and query-collision
APIs, and the documented instanced-mesh body lookup / body line trace. These
documents ground source integration only; they are not native execution proof.

- [UPrimitiveComponent](https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Engine/UPrimitiveComponent?application_version=5.8)
- [UPrimitiveComponent::LineTraceComponent](https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Engine/UPrimitiveComponent/LineTraceComponent?application_version=5.8)
- [UInstancedStaticMeshComponent](https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Engine/UInstancedStaticMeshComponent?application_version=5.8)
- [FBodyInstance](https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Engine/FBodyInstance?application_version=5.8)
