# Independent World projectile execution

This is the reusable installed World-ability contract. It creates no individual skill, projectile asset, collision profile, trajectory coefficient or balance value. The existing encounter owns every accepted delivery, and the ordinary combat executor owns its packets, costs, reactions and persistent consequences.

## Authored lifetime and source authority

Existing projectile steps keep `ProjectileLifecycle.Lifetime = CastBound`. Independent lifetime is an explicit authored choice on a projectile step. It requires a positive `LifetimeMilliseconds`, explicit source-completion and cancellation behavior, a source-maintenance policy, a mode-exit policy, and `bRetireAtEncounterEnd = true`.

| Term | Supported meaning |
| --- | --- |
| `OnCastCompleted` | Retire the step at source completion, or continue its already accepted flight. |
| `OnCastCancelled` | Retire the step on cancellation, or continue its already accepted flight. Cancellation does not grant the source's terminal effects. |
| `SourceRequirement = AcceptedLaunch` | Retain original launch authority even after the source changes its current action, grant, form or living state. |
| `SourceRequirement = LivingSource` | Retain original authority only while the original source remains alive. |
| `SourceRequirement = CurrentGrantAndCapabilities` | Require the exact currently authorized native grant and its source capabilities as well as a living, retained source. |
| `OnModeExit = Retire` | Retire the delivery when the encounter leaves World execution. |
| `OnModeExit = PauseUntilWorld` | Keep the accepted flight and its actual geometry paused through the Turn phase; resume through the existing World clock. |
| `bRetireAtEncounterEnd` | End this encounter's delivery authority when the encounter closes. These flights cannot apply later damage outside that encounter. |

At ability level, `IndependentDeliverySettlement` places the original after-effects and resource grants at `SourceActionEnd` or `AfterLastDelivery`. It never creates another source owner-action. Original completion and cancellation history determine whether the terminal effects remain due. Several outstanding steps share the original source action, cost state and retained reaction budget.

The installed step still supplies its own motion interval, packet slices, range, collision radius/profile, speed, gravity, mesh, mesh transform, launch component/socket, line-of-sight requirement and dodge bypass. No substitute native geometry is manufactured. One actual projectile is launched for one authored independent step.

## Original packet and physical authority

An accepted flight retains deterministic projectile identity, original cast, source unit, skill, accepted Version and ability key, step, launch/expiry frontier, launch sequence and actual launch trajectory. Its retained source action also owns the original packet specification, cost state, random seed, completed/dispatched steps and source/target effect history.

The source can finish its animation or start another legal action without converting an existing delivery into a new cast. Its eventual impact uses the original accepted definition. It does not spend the start costs again, reroll the root action, replay source motion or borrow the source's current form. Authored first-contact costs retain their original shared cost state and affordability requirement.

Native custody is held by `UOGNativeWorldProjectileSubsystem`. A staged real actor and exact source leases exist before the launch is committed. The ordinary runner launches it through Core; subsequent lifetime and contacts belong to the subsystem and original canonical delivery. Installed World definitions and retained synthesized World definitions use their exact source closures. Synthesis recovery uses the immutable admitted recipe and current/historical kit proofs, without registering a mutable global asset for the invention.

The actual blocking collision supplies the contact. Core rechecks the issued actor and original source inside the existing transaction before the shared executor applies packets. A collision that is obstructed, out of range, ineligible, unaffordable or dodged cannot be promoted to an accepted body impact. A real environment component without an actor retains its exact component path/class and hit geometry and consumes the delivery as an obstruction; no canonical body or visibility target is invented. Opt-in native field interception uses the real field inclusion component and its original authored policy; see [native field geometry](NATIVE_FIELD_GEOMETRY_CONTENT.md).

## Observation order and recovery

An actual collision freezes its flight and retains the native hit, original canonical World frontier, issued observation order, body/component identity and transforms, collision points/normals, original line-of-sight result, and target dodge state. Observation order is not another gameplay clock.

Earlier pending native observations must settle before later commands, clock advancement or later projectile observations. Retries do not recast, advance to a new frontier or query a new scene to replace the original visibility result. Field identity can be completed after the real field's independent canonical observation. If original visibility was unavailable, the raw observation can be saved, but contact settlement remains blocked; recovery does not invent it.

A failed settlement attempts a same-receipt checkpoint of all unsaved, still-accepted pending observations. This preserves the original gameplay error and does not award effects. A failed checkpoint remains an explicit unsaved-state dependency. The original flight cannot simply be restarted from launch to hide the failure.

Physical checkpoints retain actual position, rotation, velocity, collision configuration and pending hit/range evidence. Recovery requires exactly one snapshot for each accepted flight, with unique pending observation order and no duplicate cast-bound copy. Bodies and fields rebind before the staged projectile group is committed. Missing geometry or source proof keeps the recovery fence active. A retained real hit can outlive streaming of the original body; its saved evidence is retained, and a different body is never substituted as a new collision.

Native combat checkpoint version 19 preserves dispatched independent steps, retained source roots, settlement flags and accepted flight views. Original source history is checked without requiring an expired cast to remain the source's current action. Transient contact/terminal evaluation cannot be exported as a settled checkpoint. Encounter completion waits for the currently executing atomic delivery consequences, then evaluates the real result; unrelated outstanding flights do not keep a defeated encounter open.

## Receipts and consumers

Core uses the ordinary journal and WorldStore transaction for `combat.world_projectile_launched`, `combat.world_projectile_contact` and `combat.world_projectile_retired`. Receipts retain the original source Version/resolution, projectile/cast/step/launch sequence and exact typed physical witness. Actual range retirement retains its authored range and original hit when the leading contact point, rather than the projectile center, crossed the boundary.

The active projectile projection is attached to every canonical combat receipt, including Turn-phase receipts. Recovery compares it against the native battle state. Vitality, rewards, war observation, encounter baselines, handoff recovery and event consumers recognize the explicit receipt types. Observed combat knowledge requires an accepted body impact; merely launching, hitting an obstruction, dodging or being intercepted is insufficient.

Equipment practice must explicitly name `combat.world_projectile_contact` in the installed rule. Actual launch captures the original wearer, ItemId/model/development history and applicable behavior contract/provenance. An accepted body-contact receipt resolves that exact launch and receipt ancestry before applying the existing authored gains and thresholds. It cannot credit current-impact equipment or alias an older Turn/World-impact rule. A stable original projectile/item/profile/rule claim prevents another award for the same step; multiple-copy proficiency credit retains its original first-credit proof. Impact-time requirements have explicit launch facts available. Retained practice verification uses the immutable original evidence, without re-entering later item evolution history or re-evaluating old predicates against today's state.

The owning encounter retains these exact source leases from launch through release, including launch sources of retired flights. Recovery and later kit updates reconstruct the cumulative closure from the original launch receipts. Source preparation is staged and adopted only with the committed action. A legacy capture missing the required original proof cannot be replaced with current equipment evidence.

Tactical coordination can explicitly select `ActiveCasts`, `IndependentDeliveries` or `CastsAndIndependentDeliveries` through the existing rule library's `commitment_scope`. Missing scope retains existing active-cast behavior. Counts use each original action once, even if several of its deliveries remain, and refer to the original target commitment. They do not promise a future contact or treat pending damage as already dealt.

## Boundaries

The contract now also consumes [authored native shape and guidance](NATIVE_WORLD_PROJECTILE_TRAJECTORY_CONTENT.md): actual sphere/box/capsule collision, bounded angular tracking of an original accepted target, optional moving-target prediction and explicit target-loss behavior. Piercing, multiple spawns per step, reflection, material permeability and cross-encounter autonomous damage still require their explicit canonical mechanisms. Packet damage redirection remains a separate mechanical operation.

Compound field membership operates on observed body overlaps; it does not automatically clip the native collider or renderer. A field's source/team/condition filter cannot make its real blocking component physically permeable.

These native changes require an application update. Later authored content using the supported contracts can use the existing independently versioned cooked-package and dependency/residency path. This assignment created no cooked package or replacement assets and performed no tests, static preflight, compilation, builds or device qualification.
