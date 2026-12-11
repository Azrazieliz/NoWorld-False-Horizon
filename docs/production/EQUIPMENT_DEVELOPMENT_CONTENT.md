# Executable individual equipment development

This contract implements the reusable mechanics in the approved v0.40 source, S.3–S.6 (equipment learning, evolution, historical identity and affinity) and AX.11 (source-specific fusion/absorption). It introduces no individual item content, coefficients, universal feeding rule or independent inventory authority.

## Authoring a mechanism

Install `UOGEquipmentDevelopmentDefinition` through the ordinary definition bundle under system `equipment_evolution`. The definition names the exact physical object model, original source, prior earned stage and resulting stage. Its kind records evolution, absorption, fusion, imprinting, awakening or recognition. These labels do not manufacture additional mechanics.

Reference that definition in an existing `UOGObjectActionDefinition.ItemDevelopment` and use the existing `Enhance` action kind. The recipe still declares exact starting and resulting Rank and Quality; those may remain equal when the actual change is an earned stage, function or recognition. The action must declare work time or explicit instantaneous execution. Existing work Projects, station offers, actor authority, costs, escrow, physical inputs, interruptions and offline consequence rules remain the executing path.

The profile can require:

- An exact prior earned stage. Empty means there is no previous earned development receipt. Initial object JSON cannot grant an earned stage.
- Authored predicates over canonical facts and the actual performer, wearer, owner or item.
- An actual initiating receipt of an accepted event type, mentioning the chosen actual participant. The immutable source payload and observation tick are retained.
- Actual learned techniques of the person performing the operation, including their learned state and provenance.
- The individual item's exact affinity with its actual performer, wearer or owner, with authored value and milestone requirements.
- Constituents taken from exact recipe input row indices. Each constituent records its relation, amount and original item/modifier snapshot. Whole-instance participation is explicit.

Predicate bindings include `ruler`, `owner`, `item`, `performer`, `wearer`, `source` and `prior_development`. Facts include the actual item snapshot, `earned_stage_id`, source outcome, constituent snapshots and imprinted skill witnesses. Per-constituent predicates also receive `constituent` and `constituent_owner`. No client supplies the resulting mechanics or qualifying facts.

## Resulting functions and identity

`AddBehaviors` references actual installed `equipment_behavior` profiles for the same object model. Those profiles must set `bRequiresDevelopmentGrant`. They remain inactive on every other instance of that model. An activation receipt belongs to one physical `ItemId` and exposes the same existing native active/passive/ultimate and combat-resource definitions as ordinary equipment.

Earlier earned functions remain unless the profile explicitly lists them in `RemoveBehaviors`. The reader retains each surviving function's original activation receipt. Replacements therefore preserve their actual history instead of refreshing every old function to the latest event.

The same item retains its model and physical identity, modifiers, durability, ownership, affinity and history. Grade changes use the existing exact equipment catalog. `BestowedName` records an authored historical recognition and flows into the existing inventory and equipment review labels. Naming does not change native powers. Historical naming remains readable from its receipt even when an optional mechanical package is unavailable.

## Settlement and persistence

Qualification is part of the existing object preview and confirmation fingerprint. Apply prepares a fresh preview inside the recipe transaction, settles its real wallets and physical inputs, then commits the earned item result. Referencing a constituent never consumes it: the recipe's original `Retain`, `Consume` or `Transfer` disposition decides its fate. Consumed or transferred source instances retain their existing canonical history.

The private writer emits deterministic `item.development_applied` in the same transaction. Its `noworld.item_development.v1` payload contains the source profile/action revisions, frozen qualification, constituent snapshots, actual physical and wallet settlement, prior physical state and resulting earned stage/functions. The final `object_action_applied` retains that exact subreceipt and settlement. Replay verifies the immutable linkage without requiring the current item to remain at its original stage.

Only the service-owned `earned_development` member is added to `EvolutionStateJson`. The item's `HistoryStateJson` accumulates development receipt IDs alongside its existing ownership/physical history. No new table, generic mutable entity or duplicate equipment state is introduced.

## Runtime consumers

`FOGEquipmentDevelopmentService::Read` reconstructs the current earned result from its immutable causal chain and exact installed source revisions. `ReadBehaviorAtReceipt` reconstructs an original grant for retained encounter admission even after later evolution. Both expose the actual `equipment_evolution` and `object_action` source dependencies; the equipment profile retains its native ability/passive/resource closure.

Attachment checks, current equipment function projection, actual combat-use capture and later practice all gate earned profiles through these item-specific receipts. Effective-kit admission retains the activation receipt and sources. Current use still requires the actual worn, available, usable item and its ordinary constitution/affinity/proficiency conditions.

An equipped mutation retains the existing before/after maximum-HP transition, adds no free healing, requires the wearer to be outside a committed encounter, and resolves the resulting native kit before committing. Incompatible attachment or skill composition rolls back the recipe together with its costs, inputs and development receipts.

This source implementation has not been compiled or run through tests; those activities are excluded from the current production-engine task.
