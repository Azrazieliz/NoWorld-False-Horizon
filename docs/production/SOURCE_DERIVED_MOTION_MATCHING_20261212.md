# Source-derived native pose and trajectory matching

## Operational consumer

Automatic body routes can now reference an installed `motion_matching` definition through `FOGSharedSystemAnimationRoute.MotionMatchingDefinitionId`. The existing receiver determines the applicable semantic route from real movement/traversal, capability and gameplay ownership. For a route with this reference, a live `FOGSharedMotionMatcher` searches actual source poses and selects an original performance and source phase. Explicit gameplay events retain their existing action path.

The matcher evaluates genuine retained source samples through the current body's exact rig mapping, measures their poses and trajectories, constructs a searchable feature index, observes the actual native body and movement, compares the complete compatible candidate set and starts the selected real source at its measured phase. It does more than select an event name or rotate predefined takes.

`UOGSharedMotionMatchingDefinition` supplies compatible rigs, the actual feature part tag, source root and feature bone identities, reference facing axis, physical time horizons, source-defined search weights, transition/hysteresis timing and an explicit operational index memory budget. It is included in the animation route's required source closure and resolved-reference validation. No individual character, Version, World, animation performance or recreated source bank was authored.

## Actual measurements and search

Features can include root-relative physical bone positions, bone velocities, future root trajectory positions and facing. They use actual rig reference transforms, source/native bone correspondence, original timing and current physical body scale. A value-only evaluator supports worker construction without consulting a UObject or canonical store.

Source velocities derive from neighbouring original samples and actual playback rate. Trajectory samples evaluate the real source at declared physical horizons. Looping samples follow the original repeated pose. An optional original catalog `movement_speed_cm_per_second` measurement can supply declared in-place travel; absence remains zero and speed is never guessed from a clip name.

The native query reads the completed actual body pose, following a compatible real leader for a follower part. Successive observations provide pose velocity and movement acceleration. Query trajectories extrapolate those observed velocity/acceleration values; this is a presentation prediction, not a canonical declaration of future movement. Facing comes from the actual native character.

Normalization derives from actual source feature variance and the source-defined search weights. Constant dimensions do not invent variation. A balanced k-d tree performs exact nearest-neighbour search in that space, with deterministic source/sample tie resolution. Source-frame stride is an explicit operational sampling choice. The complete configured candidate set either fits the declared index budget or reports unavailable; it is not silently truncated and called complete.

One original clip acquisition is staged per native update using the existing shared decoder/cache and whole-body compatibility preflight. Feature extraction and tree construction run on a cancellable worker with copied values and immutable source packets. Definition and original catalog/clip leases remain retained. Source/definition revisions, rig, aliases, anatomy, outfit, capabilities, selected native part and physical scale changes invalidate the old index.

## Playback and continuity

The best source pose is compared with the continuing real source at its current phase. Source-defined minimum improvement and switch timing preserve continuity. An accepted change starts that exact shared reference clip and restores the selected phase across all mapped actual parts. Optional transition time blends the previously displayed real local pose into the advancing new source before physical pose adaptation. This is a captured-pose transition, not full inertialization or an advancing outgoing-clip crossfade.

Only compatible single-body, non-contact automatic performances enter autonomous reselection. Authored contacts, natural-completion contact, coordinated scenes and root-motion authority remain outside this selector. Combat, interactions and current gameplay ownership continue to block automatic replacement. Matching cannot confer capability, damage, contact evidence, scene authorization or canonical action results.

While an index is being prepared, the route can continue normal authentic semantic playback. Unavailable matching retains an explicit status. Rebinding/start callbacks retain the active matcher through the call and recheck receiver lifecycle before recording ownership. Interruptions reset observations so a long ownership gap is not treated as continuous pose motion.

## Source paths

- `Public/Animation/OGSharedMotionMatching.h`: source program, definition, value contracts and live matcher.
- `Private/Animation/OGSharedMotionSearch.cpp`: real source/native features, normalization, complete-budget admission, k-d tree and exact search.
- `Private/Animation/OGSharedMotionMatching.cpp`: source residency, staged acquisition, cancellable index, native observations and source-phase selection.
- Existing `OGSharedAnimationRoutes` header/source: required-definition closure, actual automatic-route consumer and lifecycle handling.
- Existing shared controller header/source: exact selected source/phase playback, real leader-pose observation and authored presentation transition.
- Existing shared reference-motion header/source: value-only original sample evaluation, source revision and optional original travel measurement.

## Exact remaining boundaries

No tests, static preflight, Unreal build, cook, runtime execution, profiler or device qualification ran in this Pro implementation slice. Independent qualification must exercise source additions/removal, part replacement, concurrent release/start, exact phase playback, leader/follower observations, LODs, scaled/nonhuman rigs, repeated loops, root/contact isolation, transition appearance and device resource use.

Search operates on installed authentic decoded reference packets. A native-only sequence without its original decoded packet remains on ordinary source playback; no substitute features or provenance are fabricated. Current sources still need valid reusable feature definitions and meaningful authored measurements; no per-character values were invented.

The index is ephemeral for one actual rig and semantic route, not a persistent cross-rig shared cache. One synchronous original packet acquisition remains indivisible; geometric indexing is off-thread. Exact k-d-tree search has no claimed worst-case frame-time bound. Physical LOD observations, loop seams, fast contact changes, stronger temporal filtering, moving outgoing-source blending and source-driven full-body secondary dynamics remain production work. Native source contact planting windows are separate. Canonical and source identity boundaries remain intact while these presentation capabilities are extended.
