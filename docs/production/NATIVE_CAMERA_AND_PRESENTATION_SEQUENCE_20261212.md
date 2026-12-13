# Native camera and presentation sequence source contract

## Scope and implementation status

This slice implements reusable native camera composition and audiovisual timing over the existing shared motion controller, semantic audio runtime, definition library, optional package host, player profile, and presentation mode. It contains no individual character, Luminous, music, voice, cinematic, or explicit animation production. It adds no gameplay event authority and no second animation clock.

The implementation is source-integrated. This document does not claim that Unreal compilation, Android cooking, device playback, perceptual camera quality, accessibility, audio mastering, or physical acceptance has passed. Those claims require their corresponding qualification evidence. Authored native definitions and actual compatible media remain inputs.

## Integrated source

| Source | Responsibility |
| --- | --- |
| `Source/OfflineGame/Public/Camera/OGNativeCameraDirector.h` and private implementation | Validated camera keys, source-time sampling, aggregate participant framing, actual native camera modifier, request ownership, arbitration and lifecycle |
| `Source/OfflineGame/Public/Runtime/OGNativePresentationSequence.h` and private implementation | Registered reusable sequence definition and receiver, exact motion generation, source cues, audio ownership, profile and interruption handling |
| `Animation/OGSharedMotionControllerComponent` | Existing native playback remains the action, clip, generation, pacing, duration and completion authority |
| `Runtime/OGSemanticAudioRuntime` | Existing verified sound, spatial attenuation, haptic, caption, mixer and event playback authority |
| `Interaction/OGFoundationInteractionHost.cpp` | Existing interaction camera command now frames actual participants through the shared geometry computation |
| `Interaction/OGSystemicInteractionRuntime` | Existing interaction camera ownership remains in control; the narrow setter accepts a validated optional horizontal field of view |

## Definition input

`UOGNativePresentationSequenceDefinition` uses the existing `presentation_sequence` system namespace. It requires the inherited stable definition identity/revision, a nonempty `OriginalSourceReference`, and authored rules. Its native receiver has the exclusive `presentation.sequence` channel. The original source string describes provenance; it does not replace authenticated package or asset custody.

Each rule selects an actual semantic `MotionAction`. An optional `RequiredSourceClip` provides an exact clip override; an explicitly authored rule without that override is the shared action fallback. Duplicate rule IDs and duplicate selectors are rejected. There are no character-specific selectors or cloned clips in the machinery.

| Input | Meaning |
| --- | --- |
| `Camera.Keys[].SourceSeconds` | Time in the actual shared source animation |
| `Orbit`, `DistanceScale`, `TargetOffset` | Orientation and framing relative to measured participant bounds; offset components are in aggregate bounds extents |
| `HorizontalFieldOfView` | Authored horizontal lens; zero preserves the underlying native lens |
| `Priority`, blend durations, collision radius | Camera arbitration and transition parameters with finite-value validation |
| `bRelativeToFirstSubject` | Optional orientation relative to an actual subject |
| `bRespectReducedMotion`, `bYieldToManualLook` | Native preference and player-control behavior |
| `bCinematic`, `ShortenedCameraSeconds` | Opt into existing repeat/Auto preferences and an explicitly authored shortened camera interval |
| `bPrivacySensitiveCamera` | Omit that camera route in privacy presentation |
| `bAllowObservedSubject` | Explicit opt-in for a local viewer observing a visible, unobstructed subject |

Each audio cue has a stable `CueId`, actual `SourceSeconds`, and the existing semantic audio event definition. Optional privacy media, loop repetition, late-join behavior, natural-completion tails, and fade duration are explicit authored decisions. Spatial sound requires actual attenuation. Caption-only events must explicitly allow captions without sound. Empty media is not treated as an audible event.

Preparation duplicates the admitted definition consumer lease and validates every referenced hard or soft sound, attenuation and haptic asset against that exact source closure. Audio preloading is asynchronous. At sequence start, camera and audio keys must fit within the actual selected source duration. The receiver neither stretches an incompatible source nor invents a timing marker.

## Actual playback and completion

The receiver discovers the owner's real native shared motion binding and subscribes to `OnNativeMotionStarted` and `OnNativeMotionFinished`. Its tick follows the motion controller. Runtime source time is read as a double from that controller, including source rate, looping and external pacing.

A newly observed running motion joins at its current source time. Past introductions are omitted unless the corresponding cue explicitly allows joining late. A cue whose actual media was not ready when crossed is omitted; it is not replayed later as though it had been synchronized. Low-frame-rate advancement handles the latest crossed repeat cue without emitting an unbounded burst of missed loops.

Natural completion is accepted only through `IsDispatchingNativeMotionCompletion(MotionId, ExpectedGeneration)`. A stale completion callback cannot finish a reentrant replacement action with the same semantic name. The captured actual source endpoint supports a final boundary cue even though the controller has already stopped and cleared its clock.

Interruption, source replacement, pacing pause, owner/view changes, leaving World presentation, canonical release, component destruction, and invalid package residency remove the relevant presentation. A pacing pause stops this receiver's media instead of allowing audio to run ahead of the paused source. Resume does not replay already crossed introductions.

Recovery rebinds the actual restored motion and its current source phase. Camera transforms and fictional presentation progress are not persisted as canonical gameplay. The existing motion/session recovery remains responsible for restoring the action itself.

## Camera ownership and composition

`FOGNativeCameraFraming` measures visible registered native mesh bounds, with an actual collision-bounds fallback. It supports non-human proportions, differently sized subjects, aggregate participant groups, the native aspect ratio and projection, authored orbit/target offsets, and camera collision sweeps. It does not move participants or assume a fixed humanoid camera distance. The interaction camera command supplies the actual relevant participant group. The sequence receiver currently supplies its own bound actor; it does not claim to author multi-role choreography.

`UOGNativeCameraDirector` installs its own nonexclusive modifier on the real local `APlayerCameraManager`. Each request retains its owner, controller, pawn, view target, subjects and optional exact source lease independently. Highest authored priority wins; later requests break equal-priority ties. Other native camera modifiers remain present.

The ordinary native camera is evaluated afresh underneath the modifier. Transitions return to that current result. The director does not restore an old pawn transform, control rotation, or view target over newer gameplay. Changes of controller ownership, possessed pawn, view target, manual look, reduced-motion policy or canonical runtime invalidate the relevant requests. Preemption retains valid competing requests; releasing one receiver does not release another receiver's camera.

`WasPresented` becomes true only after actual framing reaches the native camera output. Request acceptance alone is not evidence that a cinematic was displayed.

## Audio, privacy and player preferences

The sequence uses the local pawn's existing semantic audio runtime where available. If absent, it creates a receiver-owned runtime with a private tag, avoiding accidental reuse by another receiver. It registers unique verified event names and unregisters only its own events. It does not call a global audio stop or cancel unrelated World sounds.

Authored audio may finish after genuine natural motion completion. Interrupted audio and retiring fades retain their own source custody until playback finishes or is explicitly stopped. A changed local viewer, pawn, view target, subject visibility or canonical lifetime invalidates those tails. A privacy preference change immediately stops the receiver's current media; later cues use their explicit privacy substitute or remain omitted.

Cinematic rules use the existing `ultimate_cinematics` values: `always`, `first_time`, `shortened`, `skip_auto`, and `never`. Auto refers to the actual existing player turn Auto state. A missing shortened cut is skipped rather than fabricated. An entry is added to the existing viewed-cinematics profile list only after the actual camera was presented and the exact motion naturally completed. This is a presentation preference, not a canonical gameplay consequence.

## Remaining qualification and authored inputs

The source supports shared native presentation, not automatic production of missing media. It does not provide final character performances, facial/lip-sync tracks, music stems, voice localization, unique contact choreography, or mastered cinematics. Those require compatible authored inputs and any relevant existing specialist runtime. It does not modify upstream Asterion.

Actual devices and cooked packages must qualify camera occlusion/framing, near-field collision, aspect changes, touch/gamepad interaction, audio routing/gain, slow-frame cue behavior, package release, and natural/interrupted completion. Source correctness and an existing engine API are not substitutes for those observations.
