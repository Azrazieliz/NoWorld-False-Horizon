# Authored native projectile geometry and guidance

This extends the existing World-ability delivery. The original accepted action,
canonical costs, packet slices, field interception, contact receipts and source
leases remain the execution authority. No individual skill or asset is created.

## Geometry

`FOGWorldAbilityStep.ProjectileTrajectory.Shape` selects a real native swept
sphere, box or capsule. Sphere uses `RadiusCentimeters`; box requires the three
positive `BoxHalfExtents`; capsule requires the radius and `CapsuleHalfHeight`
at least as large as its radius. Unused dimensions must remain empty. No collider
is inferred from a mesh's appearance. The selected collider is the actor root
and the projectile movement component's updated component. Unused shapes do not
collide. The authored visual transform remains independent.

Independent-flight checkpoints retain shape, dimensions, collision responses,
position, rotation and velocity. Recovery verifies them against the exact
retained World ability, then reconstructs the same native shape. Existing sphere
checkpoints keep their previous meaning. Neither a changed source asset nor a
different collider may stand in for the saved physical witness.

## Guidance

`Guidance = Ballistic` retains existing native movement. `TrackAcceptedTarget`
requires all of the following authored inputs:

- `AcceptedTargetIndex` identifies a target in the original accepted action.
- `TurnDegreesPerSecond` gives the positive angular steering rate.
- `OnTargetUnavailable` explicitly chooses `ContinueVelocity` or `HoldPosition`.
- Optional `bPredictTargetVelocity` requires a positive `MaximumPredictionSeconds`.
- `bRequireCurrentLineOfSight` selects actual native visibility at each steering update.

The target index is validated before source-action costs. Target tracking never
searches for or selects a new individual. It resolves that original target's
actual currently bound body. Missing or occluded geometry follows the authored
loss behavior. Holding native movement does not stop the canonical lifetime or
the source action's contact window. A resumed flight retains its previous
velocity and source; no new cast is created.

Prediction solves the constant-velocity intercept equation using the current
actual target velocity and projectile speed, choosing the earliest positive
solution within the authored horizon. An unreachable intercept remains pursuit
of the actual current position. Steering rotates velocity by no more than the
authored angular rate per native frame; it does not invent acceleration, damage,
successful contact, target knowledge or a new numerical gameplay coefficient.
The existing movement component still applies authored gravity and performs
the real sweep. A target turn, obstacle, field, dodge or range boundary may
prevent impact. Only the original actual contact settlement applies mechanics.

Cast-bound and independent recovery retain the accepted target and whether
guidance was holding position. Independent validation rechecks the target
against the original retained action, including after the source has changed
form or begun another action.

## Authored physical material reflection

An independent step may now declare `ProjectileSurfaceResponses` and a positive
`MaximumSurfaceDeflections`. Each response identifies an exact native
`UPhysicalMaterial`, an authored positive speed-retention fraction no greater
than one, whether it is restricted to environmental bodies, and whether later
guidance is suppressed. A material may have only one response in that step.
Source material assets must belong to the retained definition's actual package
closure. No particular material, coefficient or individual ability is supplied.

The native collider requests its actual physical material on movement. Its
real `OnComponentHit` witness retains that material's path, incoming velocity,
normal, body classification and native observation order alongside the existing
contact geometry. Physical field interception retains precedence. A matching
material rule can reflect the incoming velocity around the real contact normal
and apply its authored retention fraction. Unmatched materials, exhausted
deflection counts, tangential contacts, initial overlaps and ordinary impacts
keep the existing terminal settlement. The launch requires the exact typed
material asset in the retained source package closure.

Each accepted deflection is a canonical `ProjectileContact` with reason
`physical_surface_deflection`, not a second cast or a damage packet. It retains
the original Version, action, skill, cost policy, packet authority, launch
origin, range boundary and canonical expiry. Original guidance continues unless
the source explicitly suppresses it; suppression does not select a new target.
The original accepted target rules still govern a later mechanical impact.
Deflection alone does not award body-contact equipment practice or transfer
damage/ownership to the surface or its owner.

The candidate checkpoint stages the derived velocity and consumed observation
without moving the live actor. Only a published canonical commit applies that
state to the same actual projectile. Native movement resumes after the original
collision callback; there is no invented clearance displacement or material
penetration. Recovery retains the exact outgoing velocity, authored source,
deflection count, guidance state and observation order. The lifecycle journal
validates monotonic real deflections followed by at most one terminal packet
contact. Previously settled deflections in retained retired-flight records
advance the next contact order after recovery. Previously saved flights without
deflection state retain zero deflections and their original meaning. Failed transactions keep the original
pending hit available for retry instead of consuming it twice.

This is source-authored material reflection. It is not damage redirection,
shared damage, ownership-changing counterattacks, field reflection or a generic
penetration solver.

## Remaining delivery work

The existing one-projectile-per-authored-step contract remains; several authored
steps can launch independent deliveries from one action. Piercing, multiple
spawns from one step, material-dependent penetration, ownership-changing
reflection and outside-encounter delivery require their own canonical contact
budgets and settlement mechanisms. This change does not claim those behaviors.
General native mesh/concave collision requires a separately supported adapter.
Native compilation, collision qualification, saved-state compatibility and
Android execution remain delegated; they were not run in this source campaign.
