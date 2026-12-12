# Native discourse and acquisition implementation — 12 December 2026

This is implementation evidence for the final cumulative campaign, not a
qualification report. No compile, build, test, cook, device session or exhaustive
audit was run for this slice.

## Native acquisition plans

The Gacha destination now opens `UOGNativeAcquisitionPlanWidget` through **DRAW
PLAN**. The editor uses positive exact integer quantities and independently
entered nonnegative spending limits for the banner currency and each compatible
ordinary ticket. Zero is the initial authorization for every resource. Optional
Identity, Version, minimum rarity, featured status and matching-result count are
combined on the same real draw. The review comes from
`UOGGameCoreSubsystem::PreviewAcquisitionPlan`; confirmation uses its retained
request and confirmation token.

The panel advances the canonical plan once per frame through
`AdvanceAcquisitionPlan`, with the exact last completed ordinal. It does not
generate results or debit resources itself. Pause, screen exit and application
backgrounding stop the driver; continuing or cancelling uses the saved canonical
plan. The plan's existing service retains ticket priority, pity, ten-pull floor
progress, independent Manifestations, approved source revision and idempotent
result receipts. Multi-pull, guaranteed and selector tickets keep their dedicated
existing controls.

The visible recent-result list is limited to 24 rows, not 24 draws or saved
results. The canonical acquisition history and Characters retain the results.
Saved plans for the current banner can be reopened without choosing another
seed. Source changes invalidate a new review. Ruler, database epoch, runtime
release and screen destination are checked before this local driver acts.

## Accepted narrative presentation

`UOGNativeNarrativePresenter` is an automatically created GameInstance subsystem.
It consumes the authenticated `FOGNarrativeAuthorshipService` presentation view,
receives committed `narrative.authored` notifications and recovers pending
presentations on World entry. Only the current viewer's disclosed text is
presented. A location-specific document waits for the current body's actual
canonical location; another pending location does not block unrelated available
discourse.

The native UMG discourse surface presents the retained title and exact text,
scrolling, pause, continue and close. It does not take protagonist decisions,
force a tutorial, change the body, freeze simulation or award knowledge. Its
separate durable viewing cursor binds the document, viewer and authored receipt.
Continuing or closing cannot act as a quest outcome or character revelation.
Unavailable physical context suspends the presentation without marking it done.

## Reusable voice and adaptive cinematic source

`UOGNarrativePresentationDefinition` is a reusable `narrative_presentation`
definition, consumable by the existing reflected native definition compiler and
authenticated package library. Its cues bind an exact UTF-8 SHA256 transcript,
source language, optional canonical speaker Identity/voice family, native voice
asset, native morph tracks, and an existing bounds-aware camera profile. It also
supports the existing canonical conversation service through exact Dialogue and
Node references. No hardcoded opening, plot, individual voice recording or
individual character asset is introduced.

Actual current canonical actor bodies supply camera bounds and compatible face
morphs. Optional speech does not substitute other text or invent a recording.
Spatial voice and subject cinematography require a real visible speaker. The
camera retains existing collision, manual-look, reduced-motion and ownership
rules. Media and authored-document sources are retained through definition
consumer leases.

`UOGSemanticAudioRuntime` now supports owned per-event pause/resume and exposes
an actual direct-waveform playback-percent callback as a native source clock.
SoundCue child percentages are not treated as a composite cue clock. Facial
tracks advance only when the exact native waveform source time is available;
unsupported device callbacks do not produce guessed lip sync. Caption and mix
envelopes freeze with the paused event, and interrupted one-shot haptics are not
replayed. Morph values are restored only while the presenter still owns their
last applied value.

## Remaining evidence and dependencies

These are real native consumers and source contracts. They do not prove literary
quality, populated narrative production, voice generation, animation quality,
device latency or visual polish. Authored/disclosed documents must come from the
operational intelligence admission path. Voice, alignment and cinematic cues
require actual compatible independent sources. The pinned Asterion authoring
workstream and its own materialization status are documented separately.

Independent Extra High and Dot work should compile and physically exercise
request resumption/cancellation, source changes, mobile interruptions, speaker
replacement, real native waveform callbacks, camera preemption, missing media,
current-body appearance and archived viewing cursor recovery. Those activities
were not executed in this Pro implementation slice.
