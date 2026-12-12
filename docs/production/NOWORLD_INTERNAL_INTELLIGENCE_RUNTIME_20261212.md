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
| `EvaluateDevelopmentInquiry` | Recheck exact source, self-owned operands and admitted development rules; return actual current qualifier/compiler evidence without learning or spending. |
| `Defer` / `Cancel` | Persist real rejection feedback and bounded reconsideration, or terminal cancellation without reversing completed gameplay. |
| `MaterializeSources` | Copy hash-verified owned package bytes from Unreal's file layer into a disposable physical cache for the actual SDK filesystem interface. |
| `FOGIntelligenceContentAdmissionService::Reconcile` | Record prospective semantic source availability, replacement and withdrawal without creating gameplay ownership or presence. |
| `Project` / `ResolveOperand` | Project appropriate meanings and recheck exact admitted definition operands plus prospective requirements. |
| `FOGIntelligenceContinuityService::Project` / `Apply` | Private evidence-linked reasoning memory, current authored assessments, immutable revisions and explicit predecessor checks. |
| `FOGCanonicalIdentityLinkService::ListPending` / `Prepare` / `Admit` | Admit explicit source-backed cross-authority links after an actual signed K07 query. |
| `ResolveExternal` / `ResolveLocal` / `ResolveManifestation` | Resolve references while retaining canonical CH, NoWorld Identity, historical local alias and independent Manifestation distinctions. |
| `FindExactAlias` | Return all exact source spelling/locale/scope matches; ambiguity is preserved. |
| `UOGGameIntelligenceSubsystem::SetWorkPaused` / `CancelJob` | Host scheduling policy and explicit canonical work cancellation. |
| `FOGIntelligenceLearnedTechniqueContext::Project` | Bounded exact projection of the actual perspective's current earned native integrations, including retained original constructions. |
| `ProjectConstruction` | Decode the real compiler's typed result into exact inspectable mechanics; format conversion alone grants no source or gameplay authority. |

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
- `nodes`, each with a distinct `id`, installed `operator`, exact `bindings`, optional exact `content_bindings` and `technique_bindings`, and `after` dependencies.
- Optional `reason`, `uncertainties` and typed `continuity`.

Participant values must occur in that role's actual candidate set. Content values are admission IDs from the exact semantic context. Unknown roles, unretained content, extra proposal fields, cycles, absent predecessors and unauthorized repetition are rejected.

Operators carry the existing `FOGWorldStrategicEventEffect` list. Payload strings exactly equal to `$binding.role` resolve only to admitted canonical entities; `$content.role` resolves only to the selected installed definition ID. The intelligence does not supply raw effect JSON, arbitrary state mutations, balancing coefficients or new native primitives. An arbitrary supported DAG can compose the existing mechanical/service primitives without a manually enumerated combination list.

A content role may define `MinimumSelections`, `MaximumSelections` and repetition permission. The default one-to-one role still accepts one admission-ID string. A variable role accepts an ordered array of exact admission IDs and `$contents.role` supplies the resulting definition-ID array to an installed payload. Each admission is revalidated independently against its exact semantic revision and prospective restriction. Empty optional roles remain explicit arrays; no source is silently selected to fill them.

Optional `bIncludeOwnLearnedTechniques` projects only the perspective's own currently available, canonically earned native integrations. It retains actual learned state, original learning receipt, current selection, source/grammar identity and inspectable native mechanics. A retained invented technique is reconstructed through its actual learning proof. Integer counters and large magnitudes remain exact strings. Inspected-record and evidence-byte grants explicitly report incomplete projections. No foreign or subordinate kit is exposed by this API, and an unavailable or sealed technique does not become an operand. This projection does not promote a local earned technique into installed global content.

`TechniqueSlots` select ordered arrays of actual learned skill IDs from that projection, optionally narrowed by source-owned native roles and skill identities. `$techniques.role` resolves the array; `$technique.role` requires exactly one selected technique. Learned source IDs remain separate from semantic admission IDs. Every actual plan step reconstructs and compares the selected learned operands again, so a preceding step that lost, changed or invalidated an input cannot reuse stale mechanics. These arrays can directly populate `skill_input_sequences`, or `selected_skill_ids` / `deselected_skill_ids` for the existing earned-kit selector.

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

## Conditional native combat inquiry

`FOGCombatCandidateEvaluation` adds a reusable read-only mechanical evaluator for supported declarative Turn encounters. It executes the existing `FOGTurnBattle::ValidateResolvedAction` and `ApplyResolvedAction` on detached values. It does not initialize/recover another encounter, invoke specialized preview executors, execute WorldStore writes under rollback, change an Auto preset, or publish a detached battle as live state.

The supported model includes actual admitted packets and their repeated conditions, source costs, resource operations, cooldowns, effect application/removal/composition/transfer/detonation, internal mechanical predicates, rules and rule budgets, periodic owner-action consequences, native passives and their authored finite root limits, succession and the existing Turn scheduler. Nothing invents missing coefficients or a second damage formula. A candidate intent supplies only source, admitted active/Ultimate skill and selected targets. The adapter builds the same generic ordinary command, with the actual source's delay, and lets the existing executor validate ownership, readiness, target expansion and consequences. Callers cannot inject resolution JSON, interrupt priority, resource costs, damage, an arbitrary delay, a reaction proof or a private ability grant.

Isolation is explicit. Specialized mechanism state, registered specialized execution, duplicate-Identity exception callbacks, World casts/deliveries/projectiles, native fields, canonical Domain projections, external trigger consumers, canonical operations, source-capability predicates and canonical/spatial/field condition nodes make the model unavailable. This is not a forecast of unsupported World or native actor behavior. Every external callback is removed before branch execution. The documented read-only skill-ownership and Rank resolvers are queried once and replaced by exact frozen value maps; an unrepresented later authority query fails. All source/target Rank channels use their actual retained values and source identities, rather than a guessed gap or multiplier.

Knowledge admission uses `noworld.known-combat-model.v1`. `CaptureObservation` produces that model for an already authorized observation producer; it does not observe an opponent, create knowledge, or select who may know it. The model contains the exact checkpoint identity plus the real typed state, admitted abilities/effects/resources/passives, internal owner-action/completion counters and frozen skill/Rank authority. JSON uses decimal strings for 64-bit counters and `FOGLargeNumber::ToExactString` for exact magnitudes. Operational consumers can inspect the actual typed mechanics instead of attempting to infer them from names or decode an opaque engine archive.

`EvaluateKnown` requires an existing fact owned by the perspective and about the exact active battle. It reuses `FOGCharacterWorldStateService::VerifyKnowledgeReceipt`, including the existing typed observation/communication participant, value, belief, confidence, language and evidence-clock proof. A later belief resolution may legitimately retain an older original evidence time; this lineage is preserved. The complete model must match the current supported model exactly. Missing, stale, partial or unsupported individual knowledge returns a generic incomplete/no-estimate result, without revealing which hidden mechanic caused the refusal. No model is automatically granted by this implementation.

Each scenario has an explicit independent sample identity and an ordered set of actor intents. The branch and all new ordinary/reaction action identities are distinct from the live encounter's RNG namespace. Opponent actions are caller assumptions, not predictions of opponent intent. Returned state, actual cloned action/event/reaction consequences and rejection reasons remain conditional under the original belief, including its unchanged confidence. No win probability, certainty, best-action claim, manufactured tactical score or future oracle is returned.

The inquiry grants bound scenario/action counts, model bytes, structural expansion, event output and serialized evidence bytes. Structural admission reserves work from the actual source packet repeats, participant count, effect/composition growth, rules and passive activation closure before each root action. These grants describe computation, not game balance or an individual's power. Cancellation is cooperative at model-admission and settled root boundaries; it is not an interrupt halfway through the existing atomic combat executor. A structural work charge is not a measurement of CPU instructions or a device latency qualification. Budget/cancellation failure delivers no partial outcome as a completed estimate.

The existing local intelligence subsystem consumes this capability through an optional source-bound protocol:

| Contract element | Actual behavior |
| --- | --- |
| `CombatModelFactKeys` | Must be existing projected `ContextFactKeys`; an empty list disables inquiries. World authors receive no exception to the combat model's knowledge requirement. |
| `combat_inquiry_contract` | The prepared SDK input declares the supported schema, exact model requirement and the installed CPU/output grants. It contains no enumerated strategy recipe. |
| `noworld.intelligence-combat-inquiry.v1` | The actual SDK result names the exact job/context, battle, model fact and candidate scenarios. Each scenario names an ID, independent sample ID and typed source/skill/target intents. Extra fields are rejected. |
| `EvaluateCombatInquiry` | Revalidates the same retained definition, source residency and canonical context as ordinary plan settlement, then evaluates the active native encounter on the game thread. The model fact must have been present in the exact input context. |
| `last_combat_inquiry` | Retains the exact request, real native capability/invocation evidence, availability, original context/grounding, source revision and conditional outcomes in the existing private job state. |
| `intelligence.combat_inquired` | A private bookkeeping receipt records that an inquiry occurred. It does not assert that a modeled combat action occurred, create a character belief or enter the Chronicle. |
| Reconsideration | The same responsibility automatically invokes its actual SDK export again with the feedback. `MaximumCombatInquiriesPerContext` limits inquiry cycles until relevant grounding changes. The final permitted inquiry still receives a follow-up invocation to consume its results. |
| `UOGGameIntelligenceSubsystem::EvaluateCombatCandidates` | Native installed planners can request the same knowledge-scoped evaluator directly over the active canonical encounter. It supplies no bypass around receipt verification. |

Ordinary proposals continue through the existing installed operator DAG and live canonical prerequisites. A conditional favorable branch grants no ability to execute its assumptions or to overwrite the actual world. No new combat content, chosen strategy, specialized individual implementation or operational intelligence package is authored by these APIs.

## Strategic and Dispatch inquiry

`FOGDispatchCandidateEvaluation` uses the real `FOGGatheringDispatch::PreviewParty` command path for alternative mission/territory/party choices. It is an owner-authorized launch review, not a fictional execution of a mission. A responsibility opts in with `bAllowDispatchInquiries` and declares candidate, total participant-selection, evidence-byte and per-grounding inquiry grants. Its perspective must be the actual canonical Ruler and `gathering_dispatch` must be among its projected semantic content systems.

The actual native result may return `schema: noworld.intelligence-dispatch-inquiry.v1`, exact `job_id`/`context_stamp` and `candidates`. Each candidate supplies an `id`, `content_admission_id`, actual `territory_id` and distinct `participant_ids`. The selected mission must be an exact discovered/admitted semantic source in the retained context. Territory and participants must already occur in that context. The evaluator revalidates the semantic revision through `ResolveOperand`, checks real secured control of the issuing holding before any stock read, checks current ownership of independent Manifestation copies, and requires actual location knowledge for a remote target. Foreign holdings cannot be queried for stock; unknown targets and non-owned parties yield no complete admission evidence.

For visible authorized choices, the existing service determines actual ownership/lifecycle, locks, active Dispatch assignments, overlapping Project commitments, source/capability qualifications, party bounds and available stock. The intelligence receives the real quote token, current start eligibility, actual rejection reason, exact source duration/recovery time, known mission briefing, source-authorized risk/tolerance and authored primary/secondary objective identities/priorities. An early rejection's default zero stock is not reported as an observed empty holding. Objectives are explicitly unevaluated for completion. There is no generated mission-success probability, no mission RNG access, no projected future claim and no invented resource transfer.

`bIncludeOwnedDispatchContext` additionally projects the issuing Ruler's existing owned orders and current independent roster with explicit result limits and completeness flags. Order projection uses the same canonical report summary as normal gameplay, retaining actual status, nuanced outcome, participants and issued/deferred times. It excludes the deterministic resolution seed and raw hidden resolver payload. Roster projection retains actual Identity, active Version, lifecycle, build label and acquisition time; it does not pretend that ownership establishes present mission availability. An operator role may explicitly use `bAllowOwnedManifestation` only with this real owner-context projection. Ordinary role validation still checks the actual entity kind and revalidates the prepared context at settlement.

The runtime records `last_dispatch_inquiry` and a private `intelligence.dispatch_inquired` receipt through the same retained-source feedback path used by combat inquiry. The SDK receives the actual launch evidence on its next invocation, can compare another permitted alternative, or can compose a canonical plan. Relevant record change renews bounded reconsideration; merely advancing the query clock does not invalidate every asynchronous answer. A selected `dispatch` operator still executes the already existing fresh preview and `Start` path, including real participant reservation, mission stages, objectives, interruption/recovery policy, consequences, Director deadlines and eventual reports. The inquiry quote itself grants no execution authority and starts no mission.

This adds operational source/party alternative reasoning and feedback over the existing mission engine. It does not claim that finite authored mission definitions, arbitrary new Domain mathematics, unacquired strategic intelligence or every possible future contingency has been invented by this implementation.

## Canonical advancement and Domain operators

The shared strategic effect executor now admits the following source-authored operators. They are available to installed intelligence plans and the other existing canonical consequence producers through the same active clock transaction. The acting individual is always the canonical context's `ActorId`; no payload can substitute another actor or fabricate command authority. Stable request IDs come from the already retained effect position. Their results are available through the existing `effect_N_result` bindings for later effects in the same batch.

| Effect kind | Exact payload | Actual service and result |
| --- | --- | --- |
| `character_advancement` | `subject_id`, existing `source_event_id`, installed `definition_id`; optional named `selections` of canonical input instances and `skill_inputs` of actual technique/primitive identities | `FOGCharacterAdvancementService` qualifies and executes the current rule. Its actual `character.advancement_applied` receipt must exist for that request and subject; an unqualified or already-consumed root is not reported as new learning. |
| `character_skill_selection` | `subject_id`; `selections` mapping actual learned skill IDs to explicit Boolean states, or ordered `selected_skill_ids` / `deselected_skill_ids` | `FOGCharacterSkillSelectionService` changes only already earned and currently eligible integrations. Duplicate or competing choices are rejected. Selection does not teach a technique, change mastery, or rewrite an installed Version. |
| `domain_crystallize` | `territory_id`, installed Domain profile `definition_id` | `FOGDomainCoreService::Crystallize` proves actual sovereignty and genesis eligibility, then returns the real Core. Lost-heart reconstruction remains governed by the existing exceptional reconstitution rules. |
| `domain_operation` | `core_id`, optional `target_id` as required by the rule, installed operation `definition_id`; actual constructors additionally require named ordered `concept_inputs` | The same Core operation enforces actual authority, costs, Reserve, cooldown, state and target prerequisites. A source-owned `ConceptSynthesis` uses the real owned construction compiler and retained native adapter. |
| `domain_fusion` | absorber `core_id`, absorbed `target_id`, installed directional fusion-rule `definition_id` | `ResolveFusion` checks current controlled Core hearts, source Concepts, actual rule eligibility and costs; returns the persistent resulting Core and Fusion lineage identities. |
| `sovereign_main_territory` | controlled `territory_id` | `SetMainTerritory` changes the existing sovereign designation through actual effective claims. |
| `sovereign_delegation` | `subordinate_id`; optional real `consent_event_id`, `territory_ids`, source-authored `permissions`, structured `authority_terms` and Boolean `revoke` | `SetDelegation` retains independent parties, verifies actual Overlord Authority and required consent or existing ownership, rejects Authority cycles and foreign-control fabrication, and records the existing grant/transfer receipts. |

Development and learned-skill selection receive the runtime's real `FOGCharacterKitMutationBoundary`. An intelligence decision cannot select its own encounter safety policy. Existing services still decide whether the action is a settled skill-only change or requires an encounter-free physical/development boundary. Learning sources, retained mastery/practice, Factor inputs, immutable synthesis proofs, source package dependencies and exact costs are validated by those services. Nested consequences use the same canonical effect executor and roll back with their owning failed action.

These bridges make source-backed autonomous development, Core planning and sovereign organization executable without duplicating any subsystem. They do not generate arbitrary learned content, a new Factor, Rank score, Domain Concept, balancing coefficient or exceptional outcome merely because a proposal asks for one. The installed source defines what actual composition and transitions are supported; operational competence still requires the admitted Asterion mechanism and its real acquired capability evidence.

## Variable source-constrained skill composition

`FOGSkillSynthesisSlot` now supports source-owned `MinimumInputs`, `MaximumInputs` and `bAllowRepeatedInputs`. Existing definitions retain their single-input defaults. A request can supply an ordered `skill_input_sequences` object whose keys are those actual input groups and whose values are exact learned-technique or admitted-primitive IDs. A role cannot occur in both `skill_inputs` and `skill_input_sequences`. The shared strict reader is used by native advancement commands, canonical strategic effects, and automatic experience through `advancement_skill_input_sequences`. The request changes source selection and order; it supplies no packet, coefficient, predicate or executable script.

The compiler expands the real selected occurrences in the source's group order and the request's order within each group. Every occurrence independently retains its actual learning/mastery checks, declared primitive compatibility, source qualification, typed native snapshot and source dependency proof. Source limits and repetition permissions are checked before expansion. Optional empty groups are supported. A variable group is not silently assigned an invented number of techniques. The envelope must remain exactly one real input or one installed source. Passive bindings can select an exact `AbilityInputOccurrence`; whole trigger conditions, action order, phase eligibility and finite activation limits remain from their actual sources.

An optional `CompositionQualificationJson` evaluates the entire actual construction after native composition. Its facts contain `source_outcome` and `synthesis`, including ordered resolved inputs, per-group actual counts, native role and exact composed structure. These facts are assembled by the compiler, never trusted from the proposal. This supports source-defined compatibility and prerequisites across an arbitrary permitted combination without enumerating every output in advance. New constructions with no contributed native mechanics beyond their envelope are declined. Earlier earned receipts remain governed by their retained proof.

Variable proofs retain contiguous zero-based occurrence identities and their exact order. Recovery rejects omitted, duplicated, reordered or additional historical inputs and reconstructs the same immutable mechanical recipe. Single-input recipe rows retain their prior shape. Whole-construction qualification evidence remains linked to the actual learning receipt. The original source-provenance checks, installed dependency requirements, earned output ownership and exact World-delivery validation still apply. A variable Turn packet list does not invent matching physical timing or projectile behavior; the installed World plan must validate the actual resulting packets.

This is supported native composition and qualification machinery. It is not evidence that an operational intelligence has learned to invent good skills, nor a mechanism for creating a new native computational primitive, arbitrary Domain mathematics or unapproved balancing coefficients.

## Current construction qualification and reconsideration

`bAllowDevelopmentInquiries` enables `noworld.intelligence-development-inquiry.v1` for responsibilities with actual own-technique context and projected `character_advancement` semantic sources. An inquiry contains the exact job/context and independent candidates. Each candidate uses the ordinary operator, participant, content and learned-technique binding contract, without `after`. Alternatives may reuse an operator because none is executed; its normal repetition permission still governs eventual live plans.

The supported inquiry operator has one `character_advancement` effect, selects this exact perspective as learner, references an actual visible cause, and resolves an actually discovered/admitted development rule. That rule must contain native Skill-invention operations only. The same canonical `FOGCharacterAdvancementService::Qualify` checks actual ownership/existence, accepted source activity, source prerequisites, mastery/practice, compatible Factor/Class influences where authored, available costs and the real native compiler. No hypothetical WorldStore mutations, rollback simulations or fabricated source events are used. Operator preconditions also run over the actual bound context.

A positive result returns the real compiler's prospective skill identity, grammar and typed ability/passive mechanics, including actual reaction abilities and a supported authored World plan. It does not publish a learned record. A missing prerequisite returns a generic `current_prerequisites_not_established` result; raw canonical predicate evidence, hidden Factor/Class data and undiscovered requirements are not copied into the intelligence's context. This inquiry does not invent a numeric merit score, claim that an ability wins a future fight, or manufacture a new balancing coefficient.

Candidate count, explicitly selected input count, output bytes and inquiry cycles have independent installed grants. Source rules additionally bound each variable input group. These are structural/request grants, not measured CPU-instruction counts or device latency evidence. A batch that cannot return its complete bounded evidence fails without publishing a partial successful assessment. The resulting private `intelligence.development_inquired` receipt retains actual native response/source evidence and `last_development_inquiry`; the same SDK export automatically receives it on its next invocation. Relevant grounding changes renew the cycle grant, and the final admitted inquiry still gets a follow-up invocation to use its result.

Qualification is narrower than permission to commit. The result explicitly does not assess the owning live encounter's mutation boundary, prior root-cause consumption, later postconditions or post-learning side effects. An accepted future proposal must use the existing advancement effect, which requalifies, enforces the real KitBoundary, pays actual costs, applies source consequences and emits the canonical learning receipt. The inquiry creates no knowledge fact, Chronicle achievement, acquisition, new native primitive, Domain Concept or score.

## Owned Domain Concept construction

The actual source-owned constructor and live power adapter are documented in [SOURCE_CONSTRAINED_DOMAIN_CONSTRUCTION_20261212.md](SOURCE_CONSTRAINED_DOMAIN_CONSTRUCTION_20261212.md). This is executable composition of existing stat effects, ambient rules, capabilities and Domain-authorized commands, with original source restrictions, exact native proof, original operation recovery and absorbed-Core lineage. It is not a fixed table of named Concept results or a claim that arbitrary Domain mathematics has been invented.

`bIncludeOwnedDomainConcepts` adds current active Concepts from Cores within this Ruler's actual effective/sovereign-domain permission. A participant role opts into `bAllowControlledCore`; a `FOGIntelligenceConceptSlot` binds its ordered Concept IDs to that exact Core role. `concept_bindings`, `$concepts.role` and scalar `$concept.role` cannot select foreign or hypothetical instances. Current source/authority/Concept state is revalidated at every plan step and the actual `domain_operation` receives explicit `concept_inputs` through its installed payload.

`bAllowDomainInquiries` enables `noworld.intelligence-domain-inquiry.v1`: independent installed operator candidates call the same read-only current construction qualifier. A positive result returns the real prospective native mechanics and exact source costs; failure to establish current prerequisites returns no hidden qualification facts. The private `last_domain_inquiry` evidence feeds the next actual SDK invocation. It grants no Concept, writes no canonical observation, predicts no combat result and does not evaluate future post-operation availability. The eventual paid Core action revalidates everything through the existing canonical transaction. Context scans, candidate/input counts, evidence bytes and inquiry cycles have explicit engineering grants; existing storage list APIs are not claimed to be paged.

The native Domain panel disables generic Apply where explicit Concept construction input is required. A dedicated native player input editor is not implemented in this slice. Internal intelligence operators and the real canonical/C++ construction entrypoints are connected; usable constructor content and acquired intelligence competencies remain actual input/evidence requirements.

## Recovery and remaining evidence

The subsystem cancels background/paused/replaced-World work and drains results by World generation. It joins cancelled workers before its source leases can outlive the package host. Pure work can be recomputed from persisted exact source/input contracts. Canonical proposals remain idempotent by job, context and node receipt identities. Internal technical status is not a player-facing narrative feed.

The upstream `ast_request` resets its cancellation flag at request ingress. A narrow cancellation before that ingress can still allow bounded native work to finish; the host discards any result after cancellation. No stronger interrupt guarantee is asserted.

Required downstream evidence remains the actual pinned native binary/build receipt, supported acquired operator packages, source-level review, Unreal/UHT compilation, native ABI execution, Android packaging, lifecycle/pressure observations, real supported mechanism behavior and device qualification. No tests, builds, training, upstream edits or fabricated content assets were performed by this implementation workstream. Routine correction and qualification remain delegated to their designated workstream.
