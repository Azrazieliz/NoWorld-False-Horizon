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

## Remaining delivery work

The existing one-projectile-per-authored-step contract remains. Piercing,
multiple spawns from one step, material-dependent penetration, trajectory
reflection and outside-encounter delivery require their own canonical contact
budgets and settlement mechanisms. This change does not claim those behaviors.
General native mesh/concave collision requires a separately supported adapter.
Native compilation, collision qualification, saved-state compatibility and
Android execution remain delegated; they were not run in this source campaign.
