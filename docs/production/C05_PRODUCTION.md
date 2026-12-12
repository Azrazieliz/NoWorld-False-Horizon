# Campaign 05 independent production continuation

Scripts/production/asterion/produce_native_surface.py now also accepts noworld.operational-morph-production.v1. Supply the existing signed invocation, trust, dependency and plan pins, operation noworld.motion_animation.motion or noworld.independent_content.motion, and definition_id, motion_id and source_clip_id for one OGSharedMotionLibrary entry. Each input track uses channel morph_weight, target equal to the exact morph name, frame equal to the layer name, and scalar arrays for start, end and both velocities. The native output plan preserves the original sequence and existing layers. Feed it to produce_native_collection.py as definition_compilation.plan. The compiler checks the actual sequence duration and the installed shared motion controller consumes MorphTracks.

No SDK, signing, native import, cook or device run. These channels do not supply skeletal retargeting, inferred lip timing, rig qualification or semantic choreography.

The collection worker now runs ordered signed exports in definition_compilation.operational_exports. Each element pins an invocation configuration by path and sha256. All configurations pin the same original native_source_plan and omit output_plan and receipt. The worker composes exports before native import and compilation and retains each real invocation under its package key. Repeated production checks the signed computation again against retained evidence. Plan-only mode checks input pins and reports counts without loading the host. A World definition keeps one source across multiple exported archetypes.

## Media

definition_compilation.media_bindings pins a noworld.native-media-bindings/1 JSON sheet with package_id, version and bindings. Every row specifies system, definition_id, selector, wave (the owning SoundWave import relative_path) and wave_sha256. Actual PCM sample rate and frame count govern timing. Selectors match explicit properties in the native template.

- narrative_presentation selects CueId, SpokenLanguage, SpeakerIdentity and VoiceFamily. Supply transcript as the exact canonical line for SHA256 matching. Optional speech_shapes list morph and keys of frame and weight. The existing presenter uses these with native voice playback time.
- score selects RuleId. presentation_sequence selects RuleId, CueId and channel (Audio or PrivacyAudio). native_presentation uses an empty selector. These resolve existing audio properties without replacing sound.
- Optional captions specify source (path and sha256 of UTF-8 plain SubRip), speaker and closed_caption. Timed voice or subtitle rows require single-pass unit pitch. Overlapping subtitle cues require another presentation strategy.

The worker derives native properties before compilation and retains the media mapping with import evidence. This supplies no recording, transcription or inferred alignment. No native qualification performed.

## Dependency hydration

The collection worker resolves same-project external bundle inputs and imported texture, material, mesh and skeleton dependencies from actual source bindings. Cross-package resolution requires declared package authority and propagates the earlier compiler's exact package and sidecar pins into the dependent import job. asset_import.order_by_dependencies can explicitly enable topological import ordering, including companion Skeleton outputs. Without this option original row order stays binding. The worker retains the resolved import plan separately and reports source dependencies and asset order during planning. Cross-project assets and pre-existing dependencies still need independently pinned source files.

## Package review

The native disable review now compares saved encounter and combat history closures plus original proof from construction, surface changes, individual activity, operations, shipments, intelligence work, identity links and semantic revisions. Review and confirmation read the same paged canonical sources. Companion package changes invalidate stale reviews. Missing proof remains advisory, active leases retain authority and private identities remain undisclosed. This synchronous read still scales with retained record count. Additional event-only sources, archive rollback, simultaneous installed revisions and device lifecycle qualification remain outstanding.

## Appearance measurement

A native OGCharacterAppearanceDefinition row can add measure_appearance as an empty object to derive its wardrobe part counts, Skeleton bindings, ordered joints, parent indices, local rest poses and morph inventory from actual pinned meshes. Existing nonempty assertions must agree. Identity, profiles, aliases, offsets, expression semantics and privacy remain authored. Optional measure_appearance.source_segments rows select wardrobe, skeleton (pinned original source Skeleton object path) and joints (source alias keys) for proportional retargeting. The compiler measures non-root rest lengths directly and rejects conflicts. Collection planning discovers same-project declared providers for wardrobe, source rig and motion clip bindings. Native compilation and physical verification remain unperformed.
