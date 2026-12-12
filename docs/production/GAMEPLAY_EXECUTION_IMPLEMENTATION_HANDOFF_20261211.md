# Gameplay execution implementation handoff — 2026-12-11

## Status and authority

This records the source implementation performed for the owner's **Complete Remaining Computational Gameplay Implementation** assignment. Continue on `work/noworld-architecture-reconciliation-20261209`, preserving its actual current head. The starting canonical commit was `0d0910f507750f8ee545bd800647cb1297364dca`.

The owner's **URGENT 3** amendment in `AGENTS.md`, committed as `7fbc504f0dbed361fdfd94435b166df4671bc0b0`, superseded the individual-content section during this execution. Subsequent work implements reusable systems. Earlier contributions remain preserved. No Luminous v4 port or individual-content completion campaign was started after that amendment. Some generic input and runtime classes retain historical character names; their shared execution changes do not constitute individual kit authoring.

These are source implementations and durable GitHub checkpoints. No tests, test development, static preflight, compilation, builds, CI investigation, packaging, installation, device qualification or owner acceptance were performed in this assignment. Existing workflows and validation were retained. Native qualification remains a separate responsibility. This document does not declare the full game or the complete principal backlog finished.

Across the six implementation checkpoints, the difference from the starting tree changes 210 files under `Source`, with 22,065 inserted and 622 removed lines. The sixth source checkpoint alone changes 70 source files with 4,690 inserted and 254 removed lines. These are cumulative Git source differences, not sums of repeated per-checkpoint file counts or a measure of qualification. The continuation README and this handoff are recorded separately from the final source checkpoint.

The protected concurrent checkout containing independent numerical, package, UI and other integration corrections was not edited or reset. Reconcile those changes against the actual published head before integrating them. There was no branch merge and no modification of Asterion repositories, original assets, signing material or saves.

## Published implementation checkpoints

| GitHub commit | Exact tree | Substantive source batch |
| --- | --- | --- |
| `bfd40b5b7282acc9b6c6a4677da2dd252912dbf7` | `c1cc0974b9c2e88171217763eaf3e67494fb3b5e` | Canonical advancement, shared mechanics, acquisition and physical World continuity |
| `ddfabb73ef02f2b617d44cc97b973a5180dcbf96` | `e78437f632a8999c2a2c3372ea1a14e7ef88fc9d` | Higher-order authority, character requirements and durable interactions; preserves the intervening owner amendment |
| `5144c729a303e1454c059aaaa598a5bac377b313` | `a78bbbf2793f56e39a3bd073fcd9d7e4524ec9ed` | Earned skill synthesis, compositional effects and coordinated combat continuity |
| `2fd4fb2ffeb0e8032f54db11b45bf83478a73e43` | `152397e4e18405297be3a67a39e214175696ff24` | Native persistent fields, actual spatial mechanics and earned equipment evolution |
| `e6c01a07a61231d8036d2f008b96c93da0ea00f7` | `d28c9c5a765833cdc78a70f1482c08915ab9020e` | Live earned-kit admission, field pulses/observation, rollback-only cancellation preview, deferred automatic advancement, and durable interaction-to-combat handoff |
| `bcdb5b7e58bb4fe6b91f76d1a1dd82fca3270318` | `00b909d2d0388b969e6236c6e2dda92fdcc75916` | Independent physical projectiles, original-source settlement/recovery/practice, compound fields/interception, synthesized passives, tactical delivery commitments and same-ItemId model development with native refresh |

The prior intermediate handoff commit `6a8149ae873af8c3d6aa40cc12abb88575e8a785` is preserved as the sixth source batch's actual parent. Implementation continued after that handoff. The final source commit is the last row above; the containing GitHub commit of this updated document identifies its separate handoff publication.

Publication used the exact canonical remote parent and a non-forced expected-head update. The source trees were compared as Git objects for publication integrity. That comparison is not a compilation, static preflight or gameplay test.

## Character existence, progression and higher-order authority

### Actual character facts and qualification

Character requirements now resolve actual canonical identity, Version, lifecycle, constitution, injuries, capabilities, skills, Classes, Factors, equipment and proficiency facts through the existing character and WorldStore services. Factor development retains actual source and causal-lineage evidence. Higher-order qualification for Crown, Grand and Transcendence consumes canonical facts and installed definitions instead of accepting a caller's assertion that the result was earned.

Advancement has installed definitions, qualification, causal observation and execution paths. It is invoked through the existing World strategic commands and automatic Living World execution, with the existing transaction and clock. Personal World and Fantasm progression contributes authored capability and skill sources to the effective kit. This does not invent eligibility thresholds, progression amounts, powers or individual manifestations.

Primary sources: `Progression/OGCharacterAdvancementDefinition`, `OGCharacterAdvancementQualification`, `OGCharacterAdvancementObservation`, `OGCharacterAdvancementService`, `OGCharacterAdvancementFactorSources`, `OGFactorCausalLineage`, `OGHigherOrderProgressionService`, `Characters/OGCharacterConstitution`, and `World/OGCharacterRuleFacts`.

### Effective kits and equipment functions

`OGCharacterEffectiveKit` composes the installed Version with selected learned skills, actual usable equipment functions, personal World/Fantasm grants and synthesized active, ultimate and passive techniques. It retains exact authority JSON, typed source snapshots and separate learning/selection receipts. Synthesized passives contribute their proven trigger rules and reaction executors without granting additional ordinary commands. Replacement chains are deterministic, protect the existing exclusive native mechanisms and reject contradictory ownership. Current execution checks actual ownership, custody and capability; sealed, lost, suspended or deselected grants remain unavailable.

Equipment behavior depends on the actual owned item, authored body/slot compatibility, affinity, proficiency, grade/rank/quality and durability conditions. Combat practice uses the exact item capture and enclosing combat receipt. The implementation adds no universal practice rate. Installed `equipment_evolution` definitions execute enhancement qualification, constituent dispositions and settlement through the existing object-action transaction. Development keeps the same ItemId and supports an explicitly authored `ResultObjectId` model change. It preserves owner, custody/container/binding, creation tick, modifiers, affinity, exact durability and unrelated history; it supplies neither target-model defaults nor a free repair. A different model must satisfy the actual wearer's body/slot and compatibility, and installed behavior changes must be explicit.

Model transitions retain both object definitions and exact before/after state in the development receipt, linked to the final object action. Effective-kit source proof records the model and exact development receipt at admission, so a later model change does not rewrite a historical kit. A legacy tick-only witness at a same-tick model change remains ambiguous rather than selecting by GUID or guessing order. The native equipment presenter observes the committed model transition, prepares the new assets before releasing the old visual source, and reports missing/incompatible assets while preserving the previous presentation. Background timed work uses that same physical refresh path. These transformations retain the outside-encounter permanent-development boundary.

Independent projectile practice now captures the original wearer, ItemId, exact model/development witness and explicitly applicable behavior rules at actual launch, after pre-launch field consequences. The accepted contact resolves its unique immutable launch and real combat receipt ancestry. It uses those original sources and the existing authored gains/thresholds, with impact-time requirements and explicit launch facts. Merely launching, colliding with an obstruction, dodging, intercepting or retiring grants no automatic practice. An existing Turn/World-impact rule is not silently aliased to the new contact type.

Practice claim identity binds battle, original projectile/cast/step, ItemId, profile and rule. Repeated receipt attempts cannot claim the same step again; multiple equipped copies retain the existing once-per-profile/rule proficiency credit with its exact first-credit receipt. Later equipment/form/living-state changes do not substitute a new wearer or item. Retained proficiency evidence verifies the immutable launch/contact/rule and exact delta/grade without traversing a later model evolution that may itself cite that practice. Missing legacy launch proof remains an explicit dependency for a rule that requires it.

The encounter's definition closure retains launch-captured practice, model and development sources, including retired deliveries until encounter release. New source leases are staged with the actual owning action and adopted only after commit. Later earned-kit admission and recovery reconstruct the same cumulative closure from original launch receipts. This uses the existing provenance-acquisition authority; no additional content authority or Store is introduced.

Primary sources: `Characters/OGCharacterEffectiveKit`, `World/OGEquipmentBehaviorDefinition`, `OGEquipmentGameplayService`, `OGEquipmentProjectilePractice`, `OGEquipmentDevelopmentDefinition`, `OGEquipmentDevelopmentService`, `Objects/OGObjectActionService`, `OGObjectWorkExecution`, `Runtime/OGCanonicalCharacterPresentation`, and the Foundation character/equipment runtime. The installed contract is described in [equipment development content](EQUIPMENT_DEVELOPMENT_CONTENT.md).

### Bounded skill synthesis

`OGSkillSynthesisDefinition` supplies finite authored input slots and admissible mechanics. `OGCharacterSkillSynthesisService` selects actual earned techniques or installed primitives. Action outputs preserve their envelope and compose packets and typed operation programs with index rebasing. Passive outputs use typed passive inputs, a passive envelope, explicit trigger indices and exact bindings from a composed trigger/action position to an earned or installed ability input. Copied rules retain authored conditions, action order, targeting, reserve/leader eligibility, activation limits, priorities and unavailable behavior.

The resulting active, ultimate or passive technique has an owner/recipe-derived stable identity and retained input-DAG proof. Passive trigger IDs derive from the same immutable recipe and trigger position, preserving their activation-budget identity across selection, re-admission and recovery. Invention receipts retain the typed passive specification, exact reaction definitions and dependency provenance. `ReadRecord` verifies historical learning and selection evidence; retained mechanics reconstruct from the immutable source proof. No mutable global asset is registered for an invention.

Opening and settled same-form kit changes admit synthesized passives through the existing native passive lifecycle and reaction executor. Late admission appends exact bindings and definitions while retaining existing meters, cooldowns and activation budgets; it does not replay BattleStart, Entry or resource-change events. Historical source pinning checks every expected trigger, reaction executor and concrete effect/field/resource dependency against the retained invention. Current selection remains separate from historical execution proof.

This is executable synthesis under an authored grammar, not unrestricted invention, arbitrary scripts, invented numerical parameters or autonomous discovery of new combat laws. A copied specialized reaction retains its exact Identity/Version authority; a generic binding cannot replace its compiled action. Passive outputs use existing automatic native reaction execution and do not acquire a standalone World casting envelope. New owner meters still require authored late-admission terms.

Primary sources: `Progression/OGSkillSynthesisDefinition`, `OGCharacterSkillSynthesis`, `OGCharacterSkillSelectionService`, `Characters/OGCharacterEffectiveKit`, `Combat/OGNativeCombatPassive`, `Runtime/OGEarnedKitBoundaryPreparation`, and the opening/source-history paths in `OGGameCoreSubsystem` and `OGGameCoreEncounterDefinitions`.

### Earned grants during a live encounter

The live-boundary continuation prepares source closures before opening the action write transaction. The transaction then proves the original Store observation, definition revision, exact battle state, previous combat receipt and tick before applying the prepared result. It retains prior kit snapshots and pins their complete definition closure alongside the current kit. Old effects, fields, accepted casts, cooldowns, meters, completion evidence and activation budgets continue to refer to their original admitted sources.

New resource meters require explicit `bHasEarnedAdmissionValue`/`EarnedAdmissionValue` terms. An existing meter is neither resized nor refilled by kit admission. Missing late-acquisition terms defer the whole affected owner's update. Legacy encounters without original earned-kit proof also defer their new grants rather than manufacturing history.

Admission waits for the actual owner boundary: no held native cast, staged Turn/Ruler contact, starting World action or active body action. Legitimate nonembodied strategic Turn participants retain their canonical route. Player command staging, autonomous decisions, party assists, Ruler commands and the Core ticker synchronize before freezing the next decision. Read-only UI queries remain read-only. A source/revision/receipt cache avoids full materialization every frame while still polling genuinely temporary physical waits.

Standalone `combat.earned_kits_admitted` receipts retain the previous receipt, exact old/new kits and complete old/new authority JSON. Action-integrated admission is attached to that action's receipt. Both persist the newly pinned closure atomically with the encounter. Native checkpoint version 19 retains the historical kit sequence and independent delivery state. The trusted progression callback admits only the explicitly supported skill, skill-invention and selection cases; it is not a general bypass for permanent character mutations during combat.

Primary sources: `Combat/OGNativeKitAdmission`, `OGTurnBattleKitAdmission`, `Runtime/OGEarnedKitBoundaryPreparation`, `OGGameCoreEarnedKitPreparation`, `OGGameCoreEarnedKitSynchronization`, `OGGameCoreKitMutationBoundary`, `OGGameCoreEncounterDefinitions` and `Combat/OGNativeCombatCheckpoint`.

Automatic advancement preserves temporarily blocked opportunities rather than failing an unrelated World tick. Permanent changes reserved by an encounter and supported skill changes waiting on a native boundary retain their original request/source selections as opportunity metadata. Ready work can complete, and the existing Director reconsiders only the retained outstanding requests once their original qualification and boundary permit it. Applied markers prevent duplicate effects and costs. Typed boundary readiness distinguishes a wait from an actual Store/proof failure; malformed receipts, future-tick claims and invalid execution state remain errors. Explicit commands retain their existing mutation restrictions and concrete wait reasons; there is no arbitrary retry delay or additional clock.

## Shared mechanical execution

### Conditions, programs and consequences

The shared executor supports nested All/Any/Not conditions and typed composition programs, including sequential, first-eligible and concurrent-entry-eligibility behavior. Conditions consume actual HP, resources, statuses, capabilities, completion history, mode, canonical predicates, spatial witnesses and field membership. Capability and canonical-operation callbacks remain bound to the owning Core and its actual Store. Canonical writes cannot be performed by a detached preview merely because it copied the callback.

Resource generation, consumption, conversion and transfer use actual meters and shared reaction events. Effect programs retain authored operation ordering and original numerical semantics. Damage/healing, physical injury and restoration, equipment consequences, barriers, exceptional vitality and canonical changes continue through the existing combat and Foundation services.

Rule modifiers support authored source/recipient/instance budgets and nominal-HP floors. Status, Domain and native-field conflicts use the shared modifier executor. No categorical winner was imposed between these source families.

### Damage sharing and reaction magnitude

Authored packet redirection/sharing can act before barriers, after barriers or at nominal HP. It uses the actual recipient, checks requirements and conserves the transferred packet. It does not reroll hit, critical or defense calculations at the recipient. Recipient-path protection rejects cycles. Physical field interception has a separate actual-contact path described below.

Reaction effects can consume exact retained event magnitudes, including HP damage/healing, barrier absorption, overheal barrier and redirected packet amounts. They resolve the original source sequence rather than accepting a caller's fabricated magnitude. Receipt-only skills are not exposed as ordinary commands.

### Effect propagation and transformation

Replacement and propagation preserve explicit magnitude, stack, lifetime and balance-source inheritance. The destination must accept the effect before the source is consumed. Parent instance, holder, definition and source proof remain recoverable. The implementation does not infer an exchange rate between owner-action and World-time lifetimes.

### Persistent fields, geometry and pulse clocks

Fields use the authored native actor class, actual sphere/box/capsule components, installed presentation assets and real bound anchor/body/socket. There is no fallback invisible field or invented radius. A definition can retain its original single-component form or supply distinct inclusion/exclusion components with `Any` or `All` composition. Raw membership comes from actual per-body native overlaps; effective membership applies authored presence, team and condition rules. Condition projection cannot recursively claim its own effective membership as evidence. Composition is over observed body memberships, not an invented polygon Boolean or automatic clipping of colliders/renderers.

Each observed volume retains its exact component, shape, native transform, scaled query dimensions, object channel, real collision responses and canonical members. Aggregate membership must agree with the authored composition. Native preparation and recovery compare those witnesses. Geometry/response changes are independently observed even if the aggregate membership stays the same; pending placement queries do not move the active actor. Older single-volume snapshots can rebind through the real source, while new compound fields require their complete rows.

Compatible field conflicts combine only where all authored sources permit addition. Exclusive conflicts use explicit priority; unresolved top ties and contradictory policies are rejected. Stats and rule effects use the same shared executor as other mechanical sources. Lifecycle-only fields are supported explicitly.

Begin/end operations retain the originating ability/version/action/operation/target evidence. Source, anchor, death and encounter collapse use the declared lifecycle. Field pulses have explicit owner-action and World-millisecond intervals. Zero disables the corresponding pulse clock. Due pulses use current effective membership, the existing reaction executor and the existing clock domains. Empty membership does not fabricate a target. Finite lifetimes and overflow bounds remain explicit; no universal clock conversion or hidden periodic rate was introduced.

Native field preparation acquires exact sources before the write lock and stages projection work. Committed active transforms change at native commit. Recovery reconnects actual bodies, assets and geometry and verifies retained membership/placement without replaying entry events. Source/dependency closure is cycle-safe: native field-observation edges are distinguished from construction dependencies, while authored structural dependency cycles remain rejected.

Real field entry/leave consequences are separately committed as `combat.native_fields_observed` before an attempted action. If those consequences defeat the actor, rejecting the subsequent action cannot undo the field consequence. Movement ticks query a detached geometry/recipient projection first, avoiding a write transaction for unchanged fields. Save boundaries observe pending actual changes before checkpointing. Original phase-completion sponsors survive only the exact permitted chain of boundary receipts; they are not silently retargeted to the newest event.

Opt-in projectile interception requires an actual blocking hit on an inclusion component of a committed field actor. Its source/team filter and shared condition use the field owner and the projectile's original owner. Accepted interception retires that original delivery in the shared contact transaction, dispatching `OnFieldProjectileIntercepted` with its exact field activation and projectile source evidence. No replacement hit roll, shield HP, reflection or packet is invented. A nonmatching interception policy does not make a real blocking collider permeable. Source/capability/condition dependencies use the same closure and reaction budget as other field mechanics.

Primary sources: `Combat/OGNativeCombatField`, `OGTurnBattleFields`, `OGNativeBattlefieldSubsystem`, `OGNativeFieldEventEvidence`, `OGTurnBattleProjectileInterception`, `OGNativeCombatSpatialQuery`, `OGTurnBattleWorldEffects`, `Runtime/OGGameCoreBattlefields`, and package definition/consumer closure code. The installed contract and physical limits are in [native field geometry content](NATIVE_FIELD_GEOMETRY_CONTENT.md).

## Turn, World, autonomy and physical continuity

Turn and World execution remain modes of the same canonical encounter. Shared command enumeration, actual source/target checks, native motion contacts, reactions, action-value ordering, replacement, rewards, vitality and recovery remain the execution path. Dormant leadership triggers retain their original budgets across mode changes; actual queueing, proof and dispatch require the current Turn team leader.

World party configuration and switching use actual possession and parking. QTE/assist entry uses the authored placement and actual member, with recorded return behavior and defeat fallback. Protagonist continuation remains governed by the authored encounter/party terms. The immediate three-member party rule does not cap independent allies or source-authored armies.

World-to-Turn transition releases World parking and preserves occupied lanes, while reserve promotion uses the real lane-entry/reaction path. Actual World presence, location frame, departure, death and completion are committed with the combat transition. Opt-in persistent bodies preserve the same actor across supported level handoff and hold the exact source package lease; unsupported attachment arrangements remain explicit dependencies.

Autonomous combat uses actual native geometry, approach/nav/LOS and withdrawal state. Shared legal fallback and conservative tactical forecasting operate without invented universal weights. Cooperative rules can explicitly count active casts, accepted independent deliveries, or both; a root action is counted once even if several of its projectiles remain. Missing scope preserves the earlier active-cast policy. Original target commitments remain commitments, not promised contacts. Authored held-cast response rows reference actual policy rules, phase, conditions, accepted targets, completed steps and cancellation windows. An empty response set preserves ordinary finish-cast behavior. These changes are not a claim of complete human-level planning or complete prediction of every exceptional mechanic.

### Independent projectile lifetime and physical recovery

Independent projectile steps now retain encounter-owned authority after source completion/cancellation and across the source's later actions where the installed policy permits. The author supplies positive lifetime, completion/cancellation continuation, accepted-launch/living-source/current-grant maintenance, mode-exit retirement or pause, and explicit encounter-end retirement. Original terminal effects settle at the authored source-action end or after the last delivery. Original Version/key/specification, seed, costs, target-effect history and reaction budgets stay with the accepted source action; no later impact creates a free new cast or owner-action.

`UOGNativeWorldProjectileSubsystem` owns real staged/live actors, exact source leases and retained geometry. The ordinary runner launches through Core, and actual blocking hit/range observations pass through the original canonical packet executor. Retained synthesized World abilities recover their immutable current/historical kit source and grammar/input closure without a new global asset authority. World expiry, source maintenance, phase changes and terminal encounter cleanup reconcile through the existing battle mutation and clocks.

At collision, native custody freezes the flight and records its exact hit, frontier, observation order, original LOS result and target dodge state. Core resolves earlier pending observations before later commands or clock advancement. Retries do not replay source animation, query later visibility or move the original hit to a new frontier. Missing original LOS can be durably retained as unresolved evidence, but cannot authorize settlement. A failed settlement attempts a same-receipt checkpoint of all unsaved accepted observations without replacing the original error. Failed saving remains an explicit dependency.

Physical recovery retains actual transform/velocity/collision configuration and pending collision/range evidence. It verifies exactly one snapshot per accepted flight, unique pending order, original sources and no duplicate cast-bound projection. It stages after body/field rebind and resumes only after the whole group handoff succeeds. Existing flights cannot restart from launch origin. A saved actual hit can remain evidence after its original body streams away; no replacement contact is fabricated.

The journal now uses explicit projectile launch/contact/retirement receipts. They preserve the original source Version/resolution and exact typed native witness. Every combat receipt, including Turn phase, carries its active flight projection for recovery comparison. Vitality, rewards, war observation, baseline reconciliation, handoff and event consumers recognize those types. Combat knowledge requires an accepted actual body impact. The current atomic delivery finishes its terminal effects/reactions before victory evaluation; unrelated outstanding flights do not indefinitely hold an encounter open.

Primary sources: `Combat/OGWorldProjectileRuntime`, `OGNativeWorldProjectileSubsystem`, `OGWorldAbilityDefinition`, `OGWorldAbilityExecutionComponent`, `OGWorldAbilityRuntime`, `OGNativeCombatCheckpoint`, `Runtime/OGGameCoreProjectiles`, `OGGameCoreWorldCombat`, and `OGGameCoreEncounterRecovery`. Exact authored terms and boundaries are in [independent World projectile content](NATIVE_WORLD_PROJECTILE_CONTENT.md).

### Cancellation preview under real transaction authority

`OGGameCoreWorldAbilityPreview` evaluates replacement cancellation against the exact accepted cast, pending new action, original body/controller, current receipt and authored cancellation window. Its detached candidate uses the same canonical operation executor as real combat. A rollback-only root scope in the existing SQLite Store allows balanced service savepoints but rejects an outer commit or an ordinary outer rollback. The dedicated end operation rolls back all child frames and buffered events. Injury/equipment changes may inform later preview conditions without becoming durable state.

The preview never publishes a combat receipt or reward, moves a body, prepares/commits field presentation or replaces the owned encounter. Its field scope queries existing native actors only. A new or missing field actor is explicitly unsupported in preview because arbitrary construction/BeginPlay side effects cannot be undone by a database rollback. Actual field observations settle as their own root before source freezing; the preview rejects newly discovered independent observations instead of merging their reaction budgets into cancellation. Actual cancellation and replacement still execute and revalidate separately after a successful preview.

## Durable interactions and combat takeover

Interaction entry, requirements, graph progression and physical staging use the actual participant roles, constitution/equipment/capability facts, existing shared motion and installed graph/source contract. Durable sessions retain their graph frontier, queue, action occurrence, elapsed phase, source hash/revision and exact participant claims. Suspend, resume and abandon use the existing continuity journal; resume rechecks the original source and current requirements instead of replaying the completed node.

Combat takeover is participant-specific. Sessions whose participants are not in the actual non-Removed combat roster continue. A streaming or absent native body does not erase a participant's canonical overlap. An affected session uses the ordinary suspended transition; a proved authored-condition failure first uses its existing interrupted transition, without granting unfinished action consequences. Successful suspension releases its exact claims and presentation leases. A failed write preserves its coordinator and evidence for retry.

Cleanup releases only controls still owned by that interaction. The affected body keeps its current transform and velocity; cleanup cannot restore an old scene placement over combat. Input suppression, movement freeze, privacy masking, montage-instance ownership, shared-motion generation, camera and significance controls follow their actual ownership. Party parking performs the handoff before recording its own return baseline.

Core separates the committed gameplay result from pending physical publication. It retains the exact accepted state/receipt, original action notifications, staged field transaction and required source leases until the affected interactions are durably suspended. A failed suspension does not rerun the committed action. New native work is fenced; idle retry runs before native clocks, phase dispatch and further decisions. After successful settlement, Core refreshes recovery under the same receipt, commits native field presentation and publishes the original notifications once. A delayed World start attaches its original runner to the already accepted cast without replaying costs or start execution.

The initial combat checkpoint contains an explicit pending marker with the original typed battle snapshot, exact session IDs and only the movement/privacy restoration values actually owned by those interactions. Body geometry and velocity remain actual. The physical checkpoint also retains optional explicit hidden-state evidence. This prevents a crash from treating an interaction's temporary movement freeze as the character's ordinary recovery baseline. The marker remains until the released-body checkpoint succeeds.

After process loss, recovery suspends only the named saved sessions under the original verified combat receipt. It preserves their exact durable frontier and releases only their claims; it does not need to create bodies or execute graph actions. Completed/provider-required combat records also settle this marker before their normal early return. Actual native rebind checks the original body source before applying its explicit recorded controls. Runtime teardown discards only pending staged presentation and leaves the durable combat record intact.

There is a deliberate durability boundary: if the process stops after combat commits but before interaction suspension commits, the interaction resumes from its last durable cursor/elapsed phase. Unjournaled visual-frame progress is not invented. No completion effect is replayed to compensate for that gap.

Primary sources: `Interaction/OGInteractionContinuity`, `OGInteractionCombatHandoff`, `OGInteractionCombatRecovery`, `OGSystemicInteractionRuntime`, `OGFoundationInteractionHost`, `OGInteractionParticipantComponent`, `Runtime/OGGameCoreCombatHandoff`, `OGGameCoreEncounterRecovery`, and `Combat/OGWorldPartyExecution`.

## Acquisition and canonical cross-system consequences

Acquisition retains exact idempotent pull receipts and typed results, independent Manifestation copies, the original pull proof and existing wallet, cost, pity and availability machinery. `OGAcquisitionRequest` binds request/review identity to its exact banner/rule/source event. Installed `gacha_execution` definitions supply automatic event selection, authored priority and budget. Exact retries return the original result. Existing supported one/ten pull operations remain the scope; no new bulk policy or costs were invented.

Heroic Pattern acquisition uses the existing published Identity/Version/banner mechanism. Optional source leases respect transaction ownership. Existing Director acquisition effects invoke the same service rather than creating another acquisition authority.

Canonical equipment damage/restoration has a private Core-owned route to the real Foundation condition/history mutation, bound to target, slot, ItemId, magnitude, deterministic subreceipt and current transaction. Stat reprojection, maximum-HP clamping and vitality persistence retain their original enclosing combat responsibility. Independent public equipment mutations keep their outside-encounter transition guard.

Character facts also feed object work, including actual Factor/Class/Skill/equipment/proficiency changes. The prior strategic, Living World, exploration/ecology and economy implementations remain in place; this assignment extends their real service/event/receipt connections rather than creating a second World, Director, economy or simulation clock.

## Native integration and content production boundary

Definitions enter through the existing library, native source contracts and optional package host. Encounter admission and recovery pin current and historical sources. Supported content can be supplied through the existing independently versioned cooked `.pak`/registry/dependency path. This assignment did not cook or deliver new content packages. New native C++ behavior or ABI changes can require an application release; merely adding content using already supported contracts must not be described as requiring an APK rebuild.

Asterion remains the creation pipeline. NoWorld executes the installed content offline and owns persistent identity, Manifestations, gameplay state and receipts. No Asterion model acquisition, training or online availability was added as an ordinary gameplay prerequisite.

## Specific remaining principal functionality and limitations

| Remaining item | Exact boundary |
| --- | --- |
| Further projectile mechanisms | Independent lifetime, original source retention, real contacts and physical recovery are implemented within the existing encounter. Homing, piercing, multiple spawns per step, custom shapes, reflected/redirected trajectories, material permeability and cross-encounter/outside-encounter damage require further explicit mechanisms. |
| Additional physical interception adapters | Actual included field-component interception is implemented. Other recipient adapters and trajectory redirection still need their original native contact/trajectory and authored authority. Packet redirection/sharing remains a separate supported mechanic. |
| Cancellation previews needing actor construction | Rollback-only previews can execute canonical Store consequences and query retained native fields. They cannot instantiate a newly required native field actor. Cancellation and replacement acceptance also remain separate real operations, with their original revalidation. |
| Arbitrary native field geometry | Multiple real sphere/box/capsule components support authored inclusion/exclusion and Any/All body membership. Arbitrary concave mesh CSG, terrain deformation, bespoke fracture and automatic visual/collider clipping still need native adapters and the corresponding original assets. |
| General temporal conversion | Owner-action and World pulse/lifetime execution is present. General conversion of every finite effect across hybrid phase clocks, arbitrary temporal loops and exceptional time mechanics were not invented. Existing transition constraints remain. |
| Open-ended inventive intelligence | Skill synthesis is finite and authored. Unrestricted creative invention and complete autonomous discovery/evaluation of new mechanic families are not implemented by that grammar. |
| Passive invention beyond installed semantics | Passive synthesis, trigger ownership, live admission and recovery are implemented for supported native rules. New trigger/predicate families require native extensions; generic bindings cannot replace compiled mechanism actions or broaden their exact Identity/Version authority. |
| Further equipment transformation | Installed model-changing development now preserves ItemId and exact custody/durability/history, with current and historical model proof and physical refresh. Arbitrary state migration, donor executable copying, incompatible body/slot adaptation and live permanent encounter mutation remain unsupported. A legacy tick-only witness at a same-tick model change needs an exact historical receipt. |
| Full tactical foresight | Current forecasting is conservative for mechanics it does not model; authored cooperation and held-cast responses do not constitute exhaustive long-horizon, multi-agent or exceptional-causality planning. |
| General live permanent development | The explicit live encounter exception covers earned skill/skill-invention/selection admission. Permanent form, constitution, rank, Factor, Class and equipment-evolution transitions still require their supported existing boundary; this is not a general mid-action reconstitution engine. |
| Native qualification | Headers, reflection, serialization, native API usage, package cooking, actual assets, motion contacts, input, performance and device behavior remain uncompiled and unexecuted in this assignment. |

These are known residuals from the implemented paths, not a declaration that every unlisted original specification requirement is complete. Individual content and artistic production remain intentionally deferred under the owner amendment.

## Authored inputs and isolated owner decisions

The runtime does not choose missing balance or creative values. Content must supply advancement requirements and amounts; valid active/ultimate/passive synthesis grammars, triggers, exact reaction bindings and source techniques; equipment compatibility/evolution rules, target model, explicit behavior changes and constituent dispositions; initial late-acquired meter values; field classes, geometry composition, interception policies, anchor/socket terms, conflict priorities, lifetime and pulse intervals; projectile assets, trajectory terms, source/continuation/mode/end policies and terminal settlement; actual motion semantics/contact markers; tactical policies/commitment scopes and held-cast responses; World presence frames; and acquisition banner/cost/budget/source rules.

Missing inputs should be recorded per definition. Do not fill them with universal defaults or claim a deferred grant was admitted. The existing code distinguishes temporary physical settlement from absent source proof and absent late-resource terms.

Factor lineage records accepted absorption, transplant and inheritance contributions with their real donor/source history. Recording that lineage alone does not consume or delete the donor; an intended physical loss or transfer must be expressed through the supported explicit consequence route. Equipment constituents likewise follow the recipe's actual disposition instead of inferring destruction from their inclusion in a history graph.

Broader behavior choices remain isolated: projectile behavior beyond the supported independent encounter contract; explicit conversions where hybrid clock domains require them; exceptional mechanics outside the supported operation families; and new grammar/policy behavior beyond the current contracts. Per-content independent-projectile continuation and source-loss choices are now explicit authored fields. No immediate owner question was necessary to implement the unaffected reusable systems.

Native World packages, original bodies/rigs, animation and authenticated contact data, meshes/materials/audio, an authorized Unreal/Android host and the existing signing/application identity remain external production dependencies. No fabricated World, substitute character sheet or synthetic contact evidence was supplied.

## Extra High continuation responsibilities

1. Recover the latest canonical branch and preserve the protected concurrent corrections before integrating. Do not reset to the historical starting commit or merge branches without the required authorization.
2. Independently review the actual changed source for Unreal reflection/API compatibility, private callback authority, transaction frame ownership, event sequencing, resource conservation, source closure, checkpoint compatibility and lifecycle reentrancy. This assignment's Git tree publication is not such a review.
3. Reconcile numerical/base/alter/Factor/rank/Class/development/equipment-stat work from the separate active checkout with these services. Preserve the approved equations and all existing content/assets.
4. When authorized, compile and run meaningful native checks for current/historical kit recovery, deferred source admission, held casts and staged contacts, compound geometry and interception, field entry followed by rejected action, pulse/expiry ordering, damage-sharing conservation, effect inheritance, synthesized passive trigger/budget history, same-ItemId model transition and exact acquisition replay. Include rollback-only nested transaction behavior, automatic boundary deferral, unrelated interaction continuity, pending combat publication and recovery of the initial handoff marker. Independent deliveries additionally require source completion/cancellation/next-action/form/death cases, mode/expiry/terminal ordering, original raw collision/LOS/dodge durability, pending-observation ordering, source closure, actual flight recovery and original launch equipment attribution. Do not infer native correctness from JSON shape or source existence.
5. Qualify transaction and source failures: changed Store/revision between preparation and write, optional package residency, prior-source recovery, missing bodies/rigs/socket geometry and interrupted publication. Preserve prior canonical bytes when source proof cannot be re-established.
6. Connect and qualify the detailed player-facing UI, command visibility, diagnostics, input and native presentation using the implemented service states. Detailed UI and substantial artistic production were excluded here.
7. Perform actual cooked-content, Android performance, package, install, device and owner-acceptance work only under the applicable authorization and with the real inputs. Distinguish source, compile, package delivery, device execution and owner acceptance in every report.

Further principal engine implementation remains implementation work; it must not be renamed as a test, qualification task or missing art asset. Continue from the concrete residuals above without reopening the approved game design.

## Subsequent reusable effect implementation — 2026-12-12

Continuation starts at the preceding handoff commit `f1a0c67c76504fa11ab565c991b3aa413f9d8e74`. The current branch was recovered and all writes used exact non-forced expected-head updates. The systems-only and no-tests/no-build boundaries remain in force. No Luminous-specific or individual content source was modified.

Four additional source checkpoints were published:

| Commit | Exact source tree | Implemented behavior |
| --- | --- | --- |
| `701f4c0a87467aa3dac816924b01f46902bf6933` | `150090a5755ec1a041eb8fa35e90b2a8cee7433a` | Authored World status clock isolation, deadline rebasing and retained timers |
| `66cd402064f230c2dfe43b39acb3db991594061e` | `dd6819a479b2929c9538354b22039eea9281100b` | Whole-snapshot reauthored transfer/theft and explicit higher-Authority removal |
| `3daf2d6253c80644ef5c54c07a38ed29db886e2c` | `ca154c322b0490a237f1df872219fa6a8050f595` | Historical accepted ability and Version witness for statuses and merged stack contributions |
| `2d974f6d2a33a0f54579d1cd58d456fd118eacb5` | `c5b3d98361569178cd1c49e1b70d60743e1d25ab` | Standalone clock isolation and authored aggregate periodic detonation |

The GitHub comparison to the preceding handoff reports **13 source files changed, 486 insertions and 79 deletions** across these four source checkpoints. The four accompanying authoring contracts and this continuation entry are separate documentation. This is Git source evidence only, not native execution or an exhaustive independent review.

The original v0.40 M and Q.9 effect architecture authorizes these mechanisms. World freeze reuses the actual due-event scheduler and preserves elapsed time only for the selected statuses' lifetime/periodic deadlines. Overlapping freeze scopes shift each status once. Other World clocks remain unaffected. ClockIsolation provides this mechanic without requiring an invented stat or barrier payload. Higher-Authority removal explicitly requires a greater positive authored Authority than the unremovable status, not a specificity/Rank/lexical tiebreaker. Ordinary dispel priority is unchanged.

Transfer/theft use the existing composition application transaction. They require explicit reassignment of ongoing credit to the acting source and transfer the complete captured stack/magnitude/lifetime/pulse/layer state. If the destination cannot admit the full snapshot without an implicit merge or refresh, the donor remains; an actual failed mutation rolls back. The original source/holder and application lineage remain in the receipt. Detonation explicitly selects a positive authored pulse count or the actual finite remaining schedule, and original or acting credit. It consumes the selected status and settles one aggregate periodic damage/healing packet through the actual shared rules. It does not replay ticks or grant synthetic tick reactions.

New effect instances and each new merged contribution retain the exact accepted ability storage key and Version. The checkpoint validator resolves historical admitted definitions, matches the actual operation and retained receipt, and does not infer a past Version from the present character. A pre-v22 image without the original key continues to use its previous verification and may still require unavailable original evidence. Checkpoint version is now **23**; the earlier version 19 mentioned in this handoff is historical.

Authoring contracts:
- [World clock isolation](NATIVE_EFFECT_WORLD_FREEZE_CONTENT.md).
- [Transfer and exceptional removal](NATIVE_EFFECT_TRANSFER_CONTENT.md).
- [Exact effect source history](NATIVE_EFFECT_SOURCE_HISTORY.md).
- [Standalone clock isolation and detonation](NATIVE_EFFECT_DETONATION_CONTENT.md).

Further open effect mechanisms include original-credit-preserving transfer, authored reflection, other bespoke detonation scaling or per-tick settlement, and explicit cross-domain conversion of finite status lifetimes. Those are not replaced with the reauthored/aggregate mechanisms above. The previous principal residual table remains applicable except where these exact additions cover a supported case. No independent full-project reconciliation, mathematical integration, compile, test, build, UI, native qualification or device acceptance was performed in this continuation. The protected concurrent local checkout was not available in the current execution; no uncommitted local changes were overwritten or purportedly integrated. The latest canonical GitHub branch is the durable continuation authority.
