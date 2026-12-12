# Native adaptive score layers

## Runtime behavior

`UOGAdaptiveScoreDefinition` now selects independently in each source-authored `Layer`. The unnamed layer preserves the previous single-track behavior and the `Select`/`GetCurrentRule` interfaces. Named layers can carry concurrent world, civilization, Domain, battle, character or other actually authored musical material. No concrete layer, soundtrack, motif, context fact or balance value is supplied by this implementation. Each layer retains its own selected rule, pending media, minimum hold, fade and source ownership; equal-priority ties retain lexical rule ordering.

The component observes actual native presentation, encounter and traversal state. Other providers may publish non-reserved context tags, with the same prior boundary: a provider cannot replace native mode/battle/water facts. Context loss cancels obsolete loads immediately. Outgoing music uses its authored fade while a replacement loads; world-only audio stops when World presentation ends, and a source may require immediate stop on any context loss. Those strict boundaries also retire an already-fading outgoing layer. Rapid reversals can recover a still-playing fading layer without restarting its audio.

The definition itself now loads asynchronously under its exact retained source lease. Replacing the score path, releasing canonical runtime, changing ownership or ending the component invalidates its load generation and unregisters only its own events. A completion cannot activate a different path, a redirect or an unverified source. Native rule bindings retain the real source package closure through active playback and pending media. There is no synchronous score load in the runtime path.

Registration and native stop callbacks recheck ownership against the original source generation. Event names belong to that generation, and teardown detaches the old records before dispatching native callbacks. A stopped playback instance cannot acknowledge a new layer through a delayed caption callback.

## Playback and mixing

`PlaySemanticEventWithEnvelope` submits the initial instance gain before `UAudioComponent::Play`, including after a soft-asset request completes. A score starts at zero envelope gain and becomes selected only after the actual native sound starts. Silent caption tails cannot hold a musical layer or a crossfade open.

`TransitionSemanticMix` owns a second per-instance envelope. Its gain multiplies the existing authored/profile gain and transition envelope; changing the mix does not restart a crossfade or stop a silently retained layer. Repeated observations of the same target do not restart an unfinished mix transition.

Each score rule can supply a real `VoiceDuckGain`, attack and release. Defaults leave the score unchanged. Only a native voice sound whose component is playing or fading activates this duck; pending downloads, unresolved soft media, captions, stopped voices and paused voices do not. This observes the shared semantic dispatcher on the same actor. Voice start invokes a prompt refresh and normal score observations detect release. It does not impose a new player volume setting or global fixed duck coefficient.

## Boundaries

Independent layers have independent component clocks. Sample-accurate stems and tempo/beat-quantized transitions still belong to an actual authored MetaSound or need a further transport implementation; this change does not claim Quartz synchronization. It also does not create music or voice assets, synthesize speech, add voice-family selection or lip synchronization, migrate playback phase across process restart, or observe voice playback on unrelated dispatchers. Package activation and audio routing still use their existing native services and actual published assets.

This is reusable source implementation under the cumulative assignment. No tests, builds, cooks, device playback or audio qualification were run during this invocation. Follow-up qualification must include actual simultaneous layers, load cancellation, score replacement, voice start/stop/pause, fades and strict context loss, source withdrawal/release, and Android audio focus/background behavior with real supplied media.
