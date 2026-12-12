# Internal intelligence, prospective content and shared identity runtime

## Implemented boundary

The reusable runtime in `Source/OfflineGame/{Public,Private}/Intelligence` consumes the physically materialized SDK at `ThirdParty/AsterionFiles/native/include/asterion.h`. Its source pin is `0fdb60ae13975f1c1f4b2d9d5e711a82123082fe`, source tree `90f6bac78deae1861d5e96d285b9cf596e1a073e`, ABI 1. No upstream source is changed.

`UOGGameIntelligenceSubsystem` is a local GameInstance subsystem. It consumes the canonical append ledger, prepares immutable perspective snapshots, performs bounded native work on a worker, and returns every accepted gameplay operation to `FOGWorldStrategicRuntime::ExecuteGameplayAction`. It introduces neither a simulation clock nor a second authoritative World database. Native workers never receive a WorldStore, Actor or UObject.

This is executable integration source. It does not assert a packaged native binary, an installed acquired intelligence, Android execution, GPU/NPU availability, gameplay competence, or completed device qualification. If the application has no admitted native binary, only an explicitly installed deterministic fallback can execute. A fallback is recorded as such and cannot supply missing operational knowledge or identity proof.

## Public interfaces

| API | Responsibility |
|---|---|
| `FOGAsterionNativeHost::Invoke` | Exact trusted, read-only `nativeInvoke`, requiring a structured pure result and actual native receipt. |
| `FOGAsterionNativeHost::Query` | Exact root/dependency `nativeQuery` using supported `get`, `scan` or `traverse` operations. Completeness stays explicit. |
| `FOGAsterionNativeHost::ReadCanonicalCharacter` | Dedicated signed K07 `canonicalCatalog` `get` for one existing CH identity. No allocation, correction or external write method is exposed. |
| `FOGAsterionNativeHost::ReadProcessMemory` | Actual upstream process maximum/live/peak allocation counters. |
| `FOGAsterionCancellation` | Shared host cancellation and actual `ast_cancel`; every completed session closes and every returned native buffer is freed. |
| `FOGIntelligenceService::Ingest` | Bounded canonical receipt catch-up with its cursor committed with deduplicated jobs. |
| `Prepare` / `RecordPrepared` | Resolve exact historical profile, retain source closure, project perspective, persist exact inputs before native work. |
| `Settle` | Recheck context/source, validate the proposal DAG, invoke existing services atomically, and retain actual receipts. |
| `Defer` / `Cancel` | Persist real rejection feedback and bounded reconsideration, or terminal cancellation without reversing completed gameplay. |
| `MaterializeSources` | Copy hash-verified owned package bytes from Unreal's file layer into a disposable physical cache for the actual SDK filesystem interface. |
| `FOGIntelligenceContentAdmissionService::Reconcile` | Record prospective semantic source availability, replacement and withdrawal without creating gameplay ownership or presence. |
| `Project` / `ResolveOperand` | Project appropriate meanings and recheck exact admitted definition operands plus prospective requirements. |
| `FOGIntelligenceContinuityService::Project` / `Apply` | Private evidence-linked reasoning memory, current authored assessments, immutable revisions and explicit predecessor checks. |
| `FOGCanonicalIdentityLinkService::ListPending` / `Prepare` / `Admit` | Admit explicit source-backed cross-authority links after an actual signed K07 query. |
| `ResolveExternal` / `ResolveLocal` / `ResolveManifestation` | Resolve references while retaining canonical CH, NoWorld Identity, historical local alias and independent Manifestation distinctions. |
| `FindExactAlias` | Return all exact source spelling/locale/scope matches; ambiguity is preserved. |
| `UOGGameIntelligenceSubsystem::SetWorkPaused` / `CancelJob` | Host scheduling policy and explicit canonical work cancellation. |

## Native application packaging

`OfflineGame.Build.cs` includes the upstream header directly. It accepts a native binary only with its matching adjacent build receipt:

- Android: `Binaries/ThirdParty/Asterion/Android/arm64-v8a/libasterion_store.so`.
- Development Windows: `Binaries/ThirdParty/Asterion/Win64/asterion_store.dll`.
- Development Linux: `Binaries/ThirdParty/Asterion/Linux/libasterion_store.so`.

The receipt filename is the binary filename plus `.json`. Its required fields are `schema: noworld.asterion-native-build.v1`, the exact `source_revision` and `source_tree` above, `abi_version: 1`, the matching platform directory, and `sha256` of the actual binary. Binary and receipt must both be present or both absent. UBT observes both as external dependencies. Android's dedicated APL copies only the admitted arm64 binary into the APK. Desktop loading rechecks its actual SHA-256. A build receipt is build input evidence, not independent runtime qualification.

The native library remains resident after function pointers become available. Before native work, the host configures a single real process memory grant from host policy and actual available memory. Different later process grants are rejected. The SDK's `work`, `read_bytes`, `output_bytes`, `memory_bytes`, `depth` and `branches` fields are used directly. A successful `ast_open` handle envelope has a separate small ABI decoding allowance so a mechanism's tiny output grant cannot leak a successful session.

Supported SDK knowledge queries run in the same live source lease before inference. Each configured query has its own identity and a bounded page allowance. Scan cursors remain in that session; traversal truncation remains explicitly incomplete. Read/work/output/branch allowance is apportioned over the admitted query phases and final invocation. Returned knowledge pages, exact pins and invocation receipts are retained with the accepted job.

The integration currently uses the SDK's admitted native execution path. It does not invent an accelerator selector, emulate a missing backend, or claim GPU/NPU dispatch merely because the package contains accelerator-related metadata.

## Installed responsibilities

`UOGIntelligenceDefinition`, system `game.intelligence`, is immutable content. Each profile supplies an independent responsibility, objective, actual perspective kind, event subscriptions, canonical eligibility/goal predicates, installed operations and its own exact Asterion source/dependencies. No profile is required to share another profile's intelligence package.

Contexts preserve:

- Explicitly selected own-state fields and actual physical presence.
- Actual knowledge facts, belief status, confidence and evidence times/receipts.
- The actual triggering receipt, without automatically exposing its full payload to an individual.
- Typed known participants and installed operation roles.
- Optional admitted content meanings.
- Causal prior work, true executor outcomes, private continuity notes and rejection feedback.

Only World-author profiles may declare `WorldContextScopes`. Each scope selects a real entity kind through an authored relevance predicate and explicit state fields. Examination/result allowances constrain work and report incomplete context; they do not cap the World's size or an individual's power. Individual profiles cannot use those scopes or receive an author's hidden canonical assessment of a hypothesis.

The only fallback is the profile's explicitly authored operator sequence with unambiguous fixed participants. It is not advanced invention, narrative authorship or inferred competence.

## Proposal and executable composition

The result of the exported native operation is a structured object with:

- `schema: noworld.intelligence-proposal.v1`.
- Exact `job_id` and `context_stamp` from the request.
- `nodes`, each with a distinct `id`, installed `operator`, exact `bindings`, optional exact `content_bindings`, and `after` dependencies.
- Optional `reason`, `uncertainties` and typed `continuity`.

Participant values must occur in that role's actual candidate set. Content values are admission IDs from the exact semantic context. Unknown roles, unretained content, extra proposal fields, cycles, absent predecessors and unauthorized repetition are rejected.

Operators carry the existing `FOGWorldStrategicEventEffect` list. Payload strings exactly equal to `$binding.role` resolve only to admitted canonical entities; `$content.role` resolves only to the selected installed definition ID. The intelligence does not supply raw effect JSON, arbitrary state mutations, balancing coefficients or new native primitives. An arbitrary supported DAG can compose the existing mechanical/service primitives without a manually enumerated combination list.

Each node has canonical preconditions and postconditions. The executor receives a real `world.strategic_resolved` receipt, exact source and content provenance, bindings and outcome witnesses. Its existing services still enforce costs, ownership, prerequisites, availability, origins and physical consequences. All nodes and continuity updates share one owning transaction. Failure rolls back that proposal; no speculative execution is represented as a forecast.

Rejected native proposals receive actual failure feedback and can reconsider within `MaximumReplansPerContext`. Relevant canonical change renews eligibility. The feedback states that no gameplay was applied and that it is not simulation. A failed native response never becomes a success label.

## Prospective semantic integration

`UOGIntelligenceContentDefinition`, system `game.intelligence_content`, references one actual reusable gameplay definition. The library treats that subject as a real required dependency. It carries an open structured World meaning, a separate discovery-safe meaning, semantic tags, discovery fact keys and prospective requirements. This can describe characters, equipment, ecology, worlds, cultures or another real definition system without a new per-content runtime type.

Bounded reconciliation records `intelligence_content_admission` and immutable `intelligence_content_revision` entities in the existing WorldStore. Each version binds the exact descriptor snapshot, actual subject snapshot, package closure and SHA-256 fingerprint. `content.semantic_available` and `content.semantic_withdrawn` are source-availability receipts. First availability is retained. They do not assert that a person, item, location, resource, relationship or historical event exists in the World.

World-author responsibilities can subscribe to those receipts, select compatible actual geography/participants, choose admitted definition operands and compose existing origin/geography/faction/other effects. A content role can require the exact causal admission receipt, preventing it from silently substituting another installed source.

Individuals receive discovery-safe meaning only when their actual discovery fact identifies the exact `definition_system`, `definition_id` and `semantic_revision`. That projection retains belief/confidence/evidence; it never upgrades rumor to canonical truth. Hidden World meanings and semantic tags are not copied into individual context.

Package withdrawal removes current availability; historical receipts and identities remain. Active workers retain their actual package consumers until cancellation/drain completes, so package replacement cannot race a live source read.

## Persistent narrative continuity

The proposal's optional `continuity` object uses `schema: noworld.intelligence-continuity.v1` and an `entries` array. Every entry names a local `key`, an installed `rule_id`, an `interpretation`, actual participants and evidence. Existing notes require the exact `replaces_revision`. Evidence can name an actually visible retained receipt or an `evidence_nodes` entry that truly executed in the current plan. Links refer to existing or concurrently proposed notes in the same private thread.

An installed continuity rule supplies meaning/kind and actual support, contradiction and resolution predicates. For World authors, the service evaluates those predicates over the current canonical state; simultaneous support and contradiction remains inconsistent. Individuals retain interpretations and their evidence without receiving hidden truth through a Boolean answer. Older notes whose exact source rule changed retain historical assessment instead of silently adopting new meaning.

Every accepted revision emits a private `intelligence.continuity_revised` receipt and links its predecessor. These notes can retain unresolved questions, intentions, competing interpretations, themes and causal relationships without imposing a quest sequence. They do not themselves create motivation, knowledge, relationships, outcomes or player disclosure in any gameplay subsystem. Actual consequences still need executable operations. No story opening, genre decision, individual plot, fixed encounter or compulsory progression has been authored here.

## Nexus, Asterion and NoWorld identity

The read-only source investigation observed `Azrazieliz/AsterionNexus` active branch `work/nexus-production-correction-20261206` at `9f97f616a0fed59e751b0e8929d1b72db29c4f9a`. The repository's default HEAD `16995bc3a8194a064db95b6f4362314c25d59e2e` has the older specification layout. Relevant actual partner sources:

- [NexusNativeMigration.kt](https://github.com/Azrazieliz/AsterionNexus/blob/9f97f616a0fed59e751b0e8929d1b72db29c4f9a/app/src/main/java/com/asterion/nexus/NexusNativeMigration.kt): original signed K07 validates namespaces/counters; migration is not an activation grant.
- [NexusCorpusWriteback.kt](https://github.com/Azrazieliz/AsterionNexus/blob/9f97f616a0fed59e751b0e8929d1b72db29c4f9a/app/src/main/java/com/asterion/nexus/NexusCorpusWriteback.kt): historical receipt lookup, with no new Fusion canonical writes.
- [NexusCanonicalNaming.kt](https://github.com/Azrazieliz/AsterionNexus/blob/9f97f616a0fed59e751b0e8929d1b72db29c4f9a/app/src/main/java/com/asterion/nexus/NexusCanonicalNaming.kt): actual existing canonical identities, without inference from filenames.
- Pinned Asterion `native/src/canonical_catalog.rs`: admitted CH canonical namespace, source-defined historical spelling exceptions, exact aliases/locale/scope, lifecycle, independent K01 association, signed-index validation and `canonicalCatalog` query contract.

`UOGCanonicalIdentityLinkDefinition`, system `character_identity_link`, names an actual NoWorld Character Identity and an existing identifier in an exact trusted K07 source. Native lookup validates the authority's own ID rules. NoWorld does not allocate CH identifiers, invent a regex-based alternative policy, infer identity from names, or modify Nexus.

Admission retains the actual signed entry digest, canonical names/aliases, authority namespace/revision, source SHA-256, native proof, definition provenance and optional K01 association. A K01 reference remains distinct from CH identity and does not prove acquired intelligence. Revisions must explicitly name their retained predecessor and prove that revision in the SDK's signed history walk. Incomplete history outside the supplied work grant blocks the transition.

Two definitions claiming one external identity conflict. A local Identity already mapped to a different authority conflicts. Explicit local-reference migration requires the actual previously admitted local Identity; its old index remains a historical alias. Existing Versions, independent Manifestations, progression, ownership and original/procedural World individuals are never rewritten. Unmapped NoWorld-original identities retain their own authority.

## Recovery and remaining evidence

The subsystem cancels background/paused/replaced-World work and drains results by World generation. It joins cancelled workers before its source leases can outlive the package host. Pure work can be recomputed from persisted exact source/input contracts. Canonical proposals remain idempotent by job, context and node receipt identities. Internal technical status is not a player-facing narrative feed.

The upstream `ast_request` resets its cancellation flag at request ingress. A narrow cancellation before that ingress can still allow bounded native work to finish; the host discards any result after cancellation. No stronger interrupt guarantee is asserted.

Required downstream evidence remains the actual pinned native binary/build receipt, supported acquired operator packages, source-level review, Unreal/UHT compilation, native ABI execution, Android packaging, lifecycle/pressure observations, real supported mechanism behavior and device qualification. No tests, builds, training, upstream edits or fabricated content assets were performed by this implementation workstream. Routine correction and qualification remain delegated to their designated workstream.
