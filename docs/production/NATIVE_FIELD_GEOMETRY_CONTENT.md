# Native field geometry and physical projectile interception

This is the reusable installed `combat_field` contract. It defines no individual field, character, radius, duration, coefficient, renderer or collision asset. It uses the existing field activation operations, canonical encounter, WorldStore receipts, native actor residency and checkpoint path.

## Installed geometry

`FOGNativeCombatFieldSpecification` retains the existing `GeometryComponentName` single-volume form. An author can instead supply `GeometryVolumes`. Exactly one form must be present.

Each compound row identifies one distinct registered sphere, box or capsule component on the actual `PresentationClass` actor. Its `bExclude` flag chooses whether its observed participant overlaps include or exclude a body. At least one inclusion row is required. Missing, ambiguous, unsupported or unregistered components fail explicitly; the runtime creates no substitute volume.

| Field | Meaning |
|---|---|
| `GeometryComponentName` | Existing exact single-component membership. |
| `GeometryVolumes[].ComponentName` | Exact authored native component name. |
| `GeometryVolumes[].bExclude` | Remove a participant that physically overlaps this component. |
| `GeometryComposition = Any` | Include a participant that overlaps at least one inclusion component, then apply exclusions. |
| `GeometryComposition = All` | Include a participant that overlaps every inclusion component, then apply exclusions. |

These are operations on **actual per-body overlap observations**. `All` does not claim that the body's contacts occurred at one common point; exclusions do not perform automatic mesh subtraction. The actor's installed geometry, collision channels and visible renderers remain the physical and artistic sources. Disjoint regions and complex authored arrangements can use multiple real primitives. Arbitrary concave mesh collision, terrain deformation and fracture still need their actual native adapters and assets.

The existing recipient condition, ally/enemy/owner filter, reserve participation, additive/exclusive field conflict rules, explicit priorities, source lifecycle, anchor/socket, clocks and pulse intervals continue to apply after geometry establishes raw membership. Geometry does not replace those rules.

## Physical query evidence and recovery

Every newly observed field retains its ordered `GeometryWitnesses`: actual component name, shape, scaled query dimensions, native transform, object channel, real collision responses and sorted canonical participants observed in that volume. The field's aggregate membership must equal its installed composition of those witnesses.

Queries evaluate pending placement without moving the active actor. Field preparation compares the exact observed query before native publication. Actual geometry or collision-response changes participate in the existing independent `combat.native_fields_observed` boundary, even when the aggregate participant set is unchanged.

Recovery rebinds the original source and actual bodies, then compares geometry, channels, membership and placement. It does not replay entry or pulse events to reconstruct them. An older single-volume checkpoint without geometry rows can be rebound through its real source; a compound field cannot omit its rows. A changed or missing source is reported rather than approximated. Arbitrary mutable component state is not reconstructed from an animation guess.

The projection still requires the existing real renderer evidence and source package residency. Membership composition creates neither visual clipping nor a substitute environmental actor. Authored native presentation remains responsible for depicting its own geometry and field-conflict boundaries.

## Projectile interception

Interception is opt-in through `bInterceptProjectiles`. It operates on an independently retained World projectile after an actual blocking collision with an included component of a committed field actor. Staged actors, missing sources, exclusion components and caller-supplied identities cannot supply that native match. The contacted component's current shape, placement and collision responses must agree with its last independently observed field state.

`ProjectileSources` selects all sources, allies, enemies or the field owner relative to that owner. `ProjectileCondition` uses the shared mechanical condition grammar: its source is the field owner and its target is the projectile's original canonical owner. Its capability, effect, spatial and observed-field dependencies enter the existing definition closure and checkpoint requirements.

When the exact policy qualifies, the original projectile is retired inside the existing contact transaction. No source damage packet, replacement hit roll, barrier amount, shield durability or reflection behavior is invented. `OnFieldProjectileIntercepted` enters the ordinary passive reaction dispatcher with its authored priorities, finite activation limits, targets and unavailable policies. An author can use those existing reactions and conditions for actual resource costs or field removal.

For that event, the field owner and anchor retain their usual meanings. The field participant is the projectile's original source. The event preserves the exact projectile, original accepted cast, skill, Version, ability key, step and launch sequence alongside the field's activation evidence. The owning native contact receipt retains the actual hit evidence. Recovery does not replay a retired projectile or its interception reactions.

A nonqualifying mechanical interception does not make a real solid collider permeable. Its actual authored collision disposition remains in force. Material permeability, reflected or redirected trajectories, piercing, homing and custom projectile shapes require their own explicit native behavior; packet-level damage redirection is a separate supported mechanic.

## Production boundary

Field definitions and actor assets using these installed contracts can use the established independent cooked-package and residency path. These additions do not create or cook a package and do not eliminate the application update needed to introduce new native C++ behavior. Source implementation is not compilation, native asset qualification or owner acceptance; no tests or builds were run in this assignment.
