# First-class VR architecture

Status: required product scope; initial source foundation, not a playable or certified VR build.

## Product requirements
- Preserve the Android-first S26 Ultra phone experience, portrait Ruler and landscape World modes, and all existing protected gameplay pillars.
- Support both gameplay modes in VR, natively on suitable standalone headsets and via PCVR. VR is an optional presentation of the full game, not a separate edition or reduced minigame.
- No headset purchase or vendor lock-in is required to begin development. Prefer OpenXR; isolate optional vendor extensions behind capability checks.
- Full offline gameplay. One logical save/history and authoritative SQLite schema across presentations; cross-device transfer uses validated snapshots and explicit conflict handling, never concurrent writes to the same database or a raw live WAL copy.

## Presentation matrix
- Flat Ruler: existing portrait UI; immersive Ruler: seated/standing spatial command interface, scalable map/table, selection by ray or direct interaction, readable character/territory/project/dispatch/gacha/turn-combat panels.
- Flat World: existing landscape controls; immersive World: tracked stereo camera, controller and optional supported hand input, accessible action menus, physical interaction, exploration, traversal, dialogue, companions, inventory and action-combat abilities through existing services.
- Turn combat and strategic actions retain the same domain rules, RNG, costs, results and persistence. Physical gestures map to semantic in-game actions; tracking is not an authoritative world-state source. No progression advantage or mandatory VR-exclusive input.
- Existing content is shared through validated packages; different LODs, animation presentation, rendering quality and UI layouts are allowed.

## Runtime boundaries
- Gameplay mode (Ruler/World) and presentation (flat/immersive) are independent session-local axes. Initial FOGPresentationSelection lives in UOGGameCoreSubsystem; it is not saved to the world schema.
- The XR adapter must own runtime readiness, stereo session lifecycle, tracking/input action mapping and lifecycle events. No headset means normal flat startup. Enter/exit only at safe checkpoints; flush outstanding transactional gameplay commands before transition. Preserve player entity, location, party and history.
- On tracking/session loss pause unsafe interaction, clear held inputs, release XR resources and restore safe flat camera or pause/recovery UI; do not mutate gameplay state merely because hardware disconnected.
- Headset and controller poses remain transient; submit validated gameplay commands through existing domain services. World movement obeys normal traversal rules.
- Keep XR-specific rendering and input out of persistence, gacha, rules, world and combat math.

## Build and performance
- Initial project descriptor enables OpenXR on Win64 only. Native headset Android packaging must be explicitly separated from ordinary phone packaging (manifest, supported XR runtime, SDK, renderer and startup profile). Do not globally force stereo or require XR on the phone. Verify actual Unreal 5.8 compatibility before expanding the plugin allowlist.
- PCVR uses headset-supported refresh and scalable fidelity; standalone uses mobile stereo rendering, appropriate LODs, bounded visible actors, streaming budgets and supported foveation. Initial targets: sustained 72/90 Hz standalone (13.89/11.11 ms frame intervals), 90 Hz PCVR (11.11 ms), optional higher refresh only when measured. These are targets, not certification.
- Offer teleport and smooth locomotion where gameplay permits, snap/smooth turning, adjustable movement, seated/standing height, recentering, handedness, UI scale, subtitles, reduced camera effects. Never force head movement or camera shake.
- Hand tracking, eye tracking and haptics are optional capability-based enhancements; ordinary controller paths remain sufficient.

## Acceptance and release gates
1. Existing flat Android build and tests pass without headset or XR runtime.
2. Unreal compiles and runs presentation selection tests and existing core suite.
3. PCVR and standalone build/package/install independently; no desktop dependence for standalone offline gameplay.
4. Both VR modes support the full Slice 0 workflow, with parity of persistent state and deterministic outcomes for equivalent commands.
5. Switch presentations, restart, recover from session loss, and transfer validated save snapshots without data loss.
6. Verify all menus, input mapping, locomotion, interactions, accessibility and comfort on actual headsets; no simulator-only certification.
7. Profile representative crowded World and Ruler scenes, sustained frame timing, thermals, memory, battery and streaming. Select hardware by measured fidelity, comfort, performance, ecosystem support and cost. No mandatory manufacturer selected.
8. Maintain a regression matrix for every protected gameplay pillar across flat/VR, standalone/PCVR, and shared save migration. Do not mark VR complete until playable and verified.

Reference: Epic OpenXR prerequisites, https://dev.epicgames.com/documentation/unreal-engine/openxr-prerequisites-in-unreal-engine
