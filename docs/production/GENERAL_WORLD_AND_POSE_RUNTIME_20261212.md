# General World construction and shared pose runtime

This source implements reusable execution paths for the cumulative 62-section assignment and Campaign 03. It creates no individual World, character, animation, or mature scene. No compilation, cooking, tests, device run, or visual acceptance is claimed by this document.

## Canonical geographic construction

`UOGWorldConstructionDefinition` is an installed `world_construction` definition. An exact source reference, allowed canonical causes, eligibility predicate, archetypes, and dependency-ordered layers are mandatory. Archetypes contain operational properties and references, parent-tag conditions, and optional original native meshes/materials. Counts, weights, spacing, volume bounds or explicit anchors, and rejection-sampling work are authored data. Incompatible placement fails the whole plan instead of dropping requested geography or choosing a different seed.

`FOGWorldConstructionService::Build` performs deterministic value-only planning. Random streams are derived independently for the construction, layer, parent, and ordinal. Parent-relative transforms compose into the original root frame. A stable identity names every result. The native representation limit is reported; there is no invented universal World-size or population rule.

`Construct` runs inside the existing canonical gameplay transaction. It requires the real event cause, actual parent geography, matching parent Reality and local time domain, current eligibility, and installed definition provenance. It creates Locations, binds their existing Reality/time model, records operational site properties, and appends an immutable construction receipt. It grants no sovereignty, stock, inhabitants, player knowledge, or acquisition. Those require subsequent actual gameplay operations. The exact original request is idempotent and cannot reroll an existing construction. Full-precision transform values remain tied to the original receipt.

The existing strategic effect executor accepts `world_construction`. Its payload contains:

- `definition_id`: installed construction definition.
- `parent_location_id`, `reality_id`, `time_domain_id`: actual identities or existing `$binding` operands.
- `seed`: nonnegative exact decimal integer string.

The existing effect request identity supplies construction identity. Created Location identities flow into the normal `effect_N_result`, `effect_N_result_M`, and `effect_N_entity_M` bindings, so later sourced effects can develop the new geography through the same strategic services. World Director definition validation and dependency collection recognize this operation. There is no parallel mechanics or persistence engine.

## Native geographic realization

Attach `UOGWorldConstructionComponent` to the actual streamed actor containing the construction parent's `UOGWorldSimulationLocationComponent`. Supply the committed construction identity or call `RealizeConstruction` with it. The component:

1. Reads original canonical construction and current Locations.
2. Requires the original installed definition revision and package closure.
3. Finds one real, unscaled parent coordinate frame.
4. Asynchronously loads original source meshes and materials.
5. Stages instanced native geometry and individual stable Location frames.
6. Applies authored collision and navigation participation while deferring overlap updates.
7. Revalidates the full registered frame and mesh set and the native instance mappings, publishes readiness and placement together, then updates overlaps.

`ResolveHitLocation` maps a real blocking instance hit to its canonical Location. Semantic-only constructions report `SemanticOnly`; they do not claim collision or playable scenery. No arbitrary fallback meshes are generated. Consumers retain their package source until native objects are released. Source revision changes or later canonical geometric changes require the corresponding actual adapter and never regenerate original geography over persistent changes.

Native preparation now advances across game frames under operation and elapsed-time scheduling budgets. The async asset callback hands off to the `Realizing` state; it does not allocate the complete construction. Native node/instance preparation, staged coordinate registration and hidden collision-disabled mesh registration retain their exact cursors, original source lease and canonical order. These are execution budgets rather than game limits: all committed nodes remain required. Core release, source invalidation, parent-frame loss or changed canonical geography cancels and releases the staged construction. Original enum values remain unchanged; `Realizing` is appended.

Generated frames become available for body placement after the whole construction passes its final canonical/source review and native activation. Overlap listeners see the published placement frames and hit mappings. If a listener releases or replaces the construction, the old generation stops dispatching overlaps. The asset loading handle retains still-unconsumed native assets across preparation frames. Exact loaded asset identities are checked against the authored soft paths.

The budgets do not preempt a single native engine operation. Final collision/navigation activation, full canonical and native validation, parent-frame discovery and overlap updates still run in one game frame. The budgets apply per component. Further large-construction work must include those costs and actual native profiling. No frame-time result is claimed here.

Scope still requiring further implementation includes native Landscape generation, authored fracture/reconstruction, production terrain tiles, geometric connectors and navigation baking for every topology, fully incremental activation of extremely large individual constructions, and a semantic interpretation of every climate/ecology property. Current construction realizes modular installed geometry and canonical hierarchical geography. Separate authored effects remain responsible for actual ecology, civilization, resource, and population consequences.

## Additional shared pose adaptation

`UOGSharedPoseAdaptationDefinition` uses the `pose_adaptation` system and the existing binding/profile machinery. `UOGSharedPoseAdaptationReceiver` attaches to the same actual shared motion controller and body parts used by other modes. Compatible rig profiles, part tags, source-bone aliases, action applicability, and capability requirements come from installed source.

Layers refer to existing original shared-reference clips. They support ordered local-pose override or additive deltas relative to each real rig's reference pose, authored bone masks, descendant masks, weights, source-time or source-phase alignment, looping, and blend-in/blend-out. They retain exact clip consumers instead of duplicating animation assets for characters or Versions.

Physical chains name contiguous actual bones and use authored work/tolerance/adjustment values. The native solver preserves segment lengths and adapts to actual traced ground, a uniquely tagged existing component/socket, or an explicitly bound real physical anchor. Ground tracing uses real blocking contact, respects the declared collision channel, and ignores the owning body and its attachments. There are no assumed humanoid bone names. Native physical scale is taken into account when preparing target positions.

Adaptation is additional presentation over a valid original pose. Missing contact leaves the original pose; it is not a successful reach, footfall, damage event, or action-completion receipt. Source incompatibility exposes adaptation status and preserves the original valid source playback. Root/canonical actor motion and combat timing remain with their existing owners.

The actual automatic integration in this checkpoint is the shared **reference-source playback path**. The pure `FOGSharedPoseMath` solver is reusable by future cooked-animation adapters, but ordinary cooked `UAnimSequence` single-node playback is not silently described as using it. Authored anatomical joint limits, full motion matching, general physics secondary motion, every cooked-clip layering path, and production rig qualification remain separate responsibilities.

## Source-time presentation signals

The shared motion controller exposes actual source seconds/duration and emits `OnNativeMotionStarted` only after successful native playback setup. The completion helper rejects a stale old completion after a listener has started a new motion, including same-semantic replacement. Camera and audio consumers can follow real motion phase, pause, pacing, and synchronized scenes without creating gameplay contacts.

## Later Extra High / Dot execution

Compile these sources against the pinned Unreal 5.8 project and exact WP09 dependency; exercise canonical retry/rollback, interrupted asynchronous loading, source replacement, native collision/navigation, full-precision geography recovery, multiple real rig families, and callback reentrancy. Physical qualification must include actual installed source assets and real Android lifecycle interruptions. Neither a source review nor successful native compilation constitutes visual, mechanical, or owner acceptance.
