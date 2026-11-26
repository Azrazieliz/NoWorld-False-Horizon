# Implementation Order

## Phase A - Repository and contracts
- [x] initialize repository
- [x] establish Unreal project shell
- [x] stable entity ID type
- [x] event-ledger type
- [x] persistence interface
- [x] bootstrap SQLite schema
- [x] pin Unreal Engine 5.8 as the initial build target
- [x] add repository-contract CI validation
- [x] add Unreal compile/test runner workflow/configuration

## Phase B - Persistence foundation
- [x] SQLiteCore adapter
- [x] numbered migration runner
- [x] transactional unit-of-work API
- [x] online SQLite backup/restore
- [x] WAL checkpoint policy
- [x] database integrity command
- [x] stable entity persistence API
- [x] restart persistence automation test
- [x] backup/restore automation test
- [ ] compile and run the Unreal automation tests on the real build runner
- [ ] developer state inspector UI/commands
- [x] automatic rotating snapshot policy

## Phase C - Character/content identity
- [x] content-definition IDs
- [x] Character Identity
- [x] Version
- [x] owned manifestation/instance
- [x] explicit canonical-adult eligibility metadata
- [x] package manifest validation
- [x] package activation registry
- [ ] compile and run Phase C Unreal automation tests on the real build runner

## Phase D - Shared rule core
- [x] large stat/value representation
- [x] effect definitions
- [x] conditions/triggers
- [x] rule override/Authority precedence resolver
- [x] deterministic RNG/seed provenance
- [x] resolved character skill set
- [ ] compile and run Phase D Unreal automation tests on the real build runner

## Phase E - Combat proof
- [x] minimal turn executor foundation
- [x] action-combat shared-state adapter foundation
- [x] one shared character-kit/state model in both modes
- [x] defeat state handling inside battle
- [x] deterministic combat log foundation
- [x] baseline damage/hit/crit/block resolver
- [x] resource/cost/skill readiness framework
- [x] preferred succession lanes + dynamic cross-lane fallback
- [x] revival-before-succession ordering
- [x] battle/defeat/entry trigger queue foundation
- [x] deterministic full-battle replay harness/test authored
- [ ] compile and run Phase E Unreal automation tests on the real build runner

## Phase F - Shared world-state proof
- [x] physical location state foundation
- [x] separate location knowledge/discovery projection
- [x] shared authoritative Ruler physical presence
- [x] World Mode -> Ruler Mode restart/reflection test authored
- [x] Ruler Mode / World Mode use one state contract
- [x] one territory + Domain Core
- [x] aggregate resources + lazy Project engine
- [x] result-oriented dispatch framework
- [x] minimal faction/army/war state
- [ ] compile and run Phase F Unreal automation tests on the real build runner

## Phase G - Vertical Slice 0

### Checkpoint G1 - Persistent acquisition / recovery
- [x] deterministic persistent gacha service
- [x] pity / featured-guarantee persistence
- [x] duplicate acquisition accounting on the owned Manifestation
- [x] automatic rotating snapshots
- [x] diagnostics bundle

### Checkpoint G2 - End-to-end runtime harness
- [ ] persistent vertical-slice scenario harness
- [ ] Android runtime/build configuration
- [ ] lightweight performance telemetry
- [ ] real UE 5.8 compile + automation run

### Device gate
- [ ] playable Android build
- [ ] sustained S26 Ultra profiling
- [ ] first scope/performance audit

## Engineering rule

Do not implement a later simulation because the design mentions it. Implement it when a vertical player-facing requirement needs it.

## Required VR workstream (parallel to G2; not deferred until final content)
- [x] record VR as a product invariant and architecture contract
- [x] author presentation selection contract and automation test
- [x] configure initial Windows OpenXR plugin path
- [ ] build and run the presentation-selection and existing Unreal tests
- [ ] implement OpenXR capability/session detection and safe lifecycle, XR pawn and action mapping
- [ ] implement VR Ruler and World views with shared domain service commands
- [ ] implement separate standalone headset packaging/profile and certify non-XR phone startup
- [ ] implement comfort, accessibility, interactions, and VR/flat parity tests
- [ ] run the VR extension of Slice 0, including headset loss and save/restart
- [ ] profile PCVR and standalone on real hardware; select headset using measured evidence
- [ ] verify all protected gameplay pillars in VR before release
