# Shared cooked-sequence adaptation and anatomical constraints

## Runtime change

The shared motion controller now starts authentic installed Unreal sequences through `UOGSharedCookedMotionAnimInstance`, a native subclass of the engine single-node instance. Its proxy first evaluates the original sequence with the ordinary engine evaluator, then applies the same reusable source-authored masks, additive/override layers, physical IK and anatomical constraints used by decoded shared reference motion. Existing source selection, exact compatible Skeletons, shared source identity, retained package leases, canonical action clocks and source-authored contact/completion rules remain the authorities.

The engine evaluator's curves and custom attributes remain intact. Permitted root motion still uses the controller's existing collision-swept Character movement path; the new instance ignores native root-motion consumption to avoid applying that same displacement a second time. No source clip, per-character animation bank, fabricated conversion lineage or invented contact timestamp was produced.

`FOGSharedPoseFrame` separates physical observation and source access from worker evaluation. On the game thread, the receiver validates its retained definition/clip leases, samples genuine source overlays, resolves actual rig aliases and performs native ground/object/anchor queries. The worker receives only copied rig, mask, pose, constraint and target values plus a cancellation signal. Source release invalidates outstanding frames. Failed adaptation retains the valid original source pose and reports unavailable adaptation; it does not mint gameplay contact or conceal failure by completing an action.

For cooked sequences, physical probe origins come from the engine's last completed actual body pose, then the current evaluated pose receives the resulting captured physical target. Adjustment limits are applied in physical World centimeters before transformation into the current mesh frame, so source art scale does not redefine the allowed reach. A native LOD that omits an authored physical chain retains the original sequence rather than pretending the missing bones were evaluated.

## Joint limits

Each source chain can define distinct named joints with a normalized twist axis, an allowed swing cone and an ordered twist interval. Axes are expressed in the actual native reference-pose frame after existing source bone aliases resolve. A zero swing cone with a finite twist interval is a hinge; broader cones support other anatomical articulation without a universal humanoid assumption.

Constrained IK uses rotational cyclic coordinate descent with the authored iteration and tolerance terms. Every candidate joint rotation is projected into the source swing/twist range relative to the real rig rest pose. The solver preserves local translations and scales, so an unreachable target cannot be reached by stretching a limb or bypassing the joint boundary. Final blending preserves those hard angular bounds. Unconstrained chains retain the existing FABRIK path.

When a physical target is absent, source-authored joint bounds can still constrain the animated local rotations. The system does not invent an anchor to do so. Targets beyond real reach or the authored work budget may remain unreachable; neither a visually adapted tip nor an IK result is a canonical contact receipt.

## Whole-body ownership and restoration

Native leader/follower sharing now also requires compatible actual pose adaptation. Parts with different authored masks, chains, joint mappings or physical frames receive distinct native drivers for the same authentic source performance. Compatible parts still share a pose. If a new adaptation becomes active during an already grouped action and requires a different cohort, that current adapter reports unavailable; the next action selects the correct distinct drivers rather than silently ignoring a part's authored adaptation.

Cooked playback records the original native instance class/mode, sequence, rate, phase, playing state and leader attachments. Cleanup restores only instances and follower relationships still owned by the ending action, under its exact source generation. A changed body never receives an old-skeleton source, and a newer native owner is not overwritten. Pacing and phase updates address the actual driver cohort rather than indexing wardrobe followers as independent sequences.

## Source paths and implementation references

- `Public/Animation/OGSharedCookedMotionAnimInstance.h` and `Private/Animation/OGSharedCookedMotionAnimInstance.cpp`: real cooked evaluator and immutable adaptation boundary.
- `Private/Animation/OGSharedCookedMotionPlayback.cpp` and shared controller header/source: native start, current ownership, driver coordination and restoration.
- `OGSharedPoseAdaptation.h`, receiver and definition source: joint contracts, exact native bindings, physical frame capture and source lifetime.
- `OGSharedPoseMath.cpp`: anatomical projection, constrained solve and common frame application.

The implementation uses the documented native proxy extension points in Epic's [FAnimSingleNodeInstanceProxy](https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Engine/FAnimSingleNodeInstanceProxy?application_version=5.8), [UAnimSingleNodeInstance](https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Engine/UAnimSingleNodeInstance?application_version=5.8) and the synchronized [GetBoneSpaceTransforms](https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Engine/USkeletalMeshComponent/GetBoneSpaceTransforms?application_version=5.8) accessor. These are implementation references, not evidence that this repository has passed an engine build.

## Qualification and remaining production work

No tests, static preflight, engine build, cook, device execution, performance measurement or physical qualification was performed in this Pro implementation slice. Independent qualification must exercise UHT/UBT integration, cooked sequence curves/attributes, exact root and notify behavior, modular body restoration, scaled/nonhuman rigs, LOD transitions, streamed source loss, contact stability and native task scheduling.

The constrained solver has explicit source work bounds but no measured device budget. Ground probes for cooked animation observe the previous completed native pose; this is a real observation and needs temporal/contact qualification on fast movement. Full pose-search motion matching, authored contact planting windows, look-at/secondary dynamics, broad motion-source production and exact per-rig production data remain separate responsibilities. This change supplies a common operational native consumer for compatible original sources and actual anatomical constraints without claiming those additional systems or individual content packages are complete.
