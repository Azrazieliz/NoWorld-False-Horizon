# Executable individual equipment development

This contract implements the reusable mechanics in the approved v0.40 source, S.3–S.6 (equipment learning, evolution, historical identity and affinity) and AX.11 (source-specific fusion/absorption). It introduces no individual item content, coefficients, universal feeding rule or independent inventory authority.

## Authoring a mechanism

Install `UOGEquipmentDevelopmentDefinition` through the ordinary definition bundle under system `equipment_evolution`. The definition names the exact physical input model in `ObjectId`, original source, prior earned stage and resulting stage. Optional `ResultObjectId` names a different installed object model for an actual transformation; leaving it empty preserves the input model. Its kind records evolution, absorption, fusion, imprinting, awakening or recognition. These labels do not manufacture additional mechanics.

Reference that definition in an existing `UOGObjectActionDefinition.ItemDevelopment` and use the existing `Enhance` action kind. The recipe still declares exact starting and resulting Rank and Quality; those may remain equal when the actual change is a model, earned stage, function or recognition. The action must declare work time or explicit instantaneous execution. Existing work Projects, station offers, actor authority, costs, escrow, physical inputs, interruptions and offline consequence rules remain the executing path.

The profile can require:

- An exact prior earned stage. Empty means there is no previous earned development receipt. Initial object JSON cannot grant an earned stage.
- Authored predicates over canonical facts and the actual performer, wearer, owner or item.
- An actual initiating receipt of an accepted event type, mentioning the chosen actual participant. The immutable source payload and observation tick are retained.
- Actual learned techniques of the person performing the operation, including their learned state and provenance.
- The individual item's exact affinity with its actual performer, wearer or owner, with authored value and milestone requirements.
- Constituents taken from exact recipe input row indices. Each constituent records its relation, amount and original item/modifier snapshot. Whole-instance participation is explicit.

Predicate bindings include `ruler`, `owner`, `item`, `performer`, `wearer`, `source` and `prior_development`. Facts include the actual item snapshot, `earned_stage_id`, source outcome, constituent snapshots and imprinted skill witnesses. Per-constituent predicates also receive `constituent` and `constituent_owner`. No client supplies the resulting mechanics or qualifying facts.

## Resulting functions and identity

`AddBehaviors` references actual installed `equipment_behavior` profiles for the resulting object model. Those profiles must set `bRequiresDevelopmentGrant`. They remain inactive on every other instance of that model. An activation receipt belongs to one physical `ItemId` and exposes the same existing native active/passive/ultimate and combat-resource definitions as ordinary equipment.

Earlier earned functions remain unless the profile explicitly lists them in `RemoveBehaviors`. A transformation must explicitly remove every earned profile incompatible with its target model and explicitly add any authored replacement. An old-model function is neither silently erased nor allowed to execute on a different model. The reader retains each surviving function's original activation receipt. Donor snapshots and inherited relationships are evidence; they do not copy the donor's executable behavior, stats or skills.

The same `ItemId` retains its creation tick, modifiers, exact durability state, ownership, container placement, equipment binding, affinity and history. A specified `ResultObjectId` changes only its model within this retained identity; the target model's initial durability and evolution defaults are not copied over the individual state. Rank and Quality remain the recipe's explicit result. Ordinary intrinsic functions then resolve from the installed target model, while individually earned functions still require their exact activation receipts.

The preview exposes `EnhancedObjectId` and evaluates the resulting model and grades against the actual wearer's current authored body and slot rule. The operation does not automatically unequip, change slots, relocate custody or bypass work/shipment reservations. A target requiring a different attachment or state migration remains unavailable until an installed operation explicitly handles those consequences. Arbitrary evolution-state migration or donor executable copying is not provided by this contract.

`BestowedName` records an authored historical recognition and flows into the existing inventory and equipment review labels. Naming does not change native powers. Historical naming remains readable from its receipt even when an optional mechanical package is unavailable.

## Settlement and persistence

Qualification is part of the existing object preview and confirmation fingerprint. Apply prepares a fresh preview inside the recipe transaction, settles its real wallets and physical inputs, then commits the earned item result. Referencing a constituent never consumes it: the recipe's original `Retain`, `Consume` or `Transfer` disposition decides its fate. Consumed or transferred source instances retain their existing canonical history.

The private writer emits deterministic `item.development_applied` in the same transaction. Its `noworld.item_development.v1` payload contains the source profile/action revisions, frozen qualification, constituent snapshots, actual physical and wallet settlement, prior physical state and resulting earned stage/functions. A model transformation additionally records its original model, exact `object_before` / `object_after`, and source provenance for both installed model definitions. The final `object_action_applied` retains that exact subreceipt, model change and settlement. Replay verifies the immutable linkage without requiring the current item to remain at its original stage or model. The serialized contract and result for existing same-model profiles retain their previous shape.

Only the service-owned `earned_development` member is added to `EvolutionStateJson`. The item's `HistoryStateJson` accumulates development receipt IDs alongside its existing ownership/physical history. Model changes additionally retain `original_object_id`, `model_transformation_receipts` and `last_model_transformation_receipt_id`; the original witness cannot be overwritten by a subsequent transformation. No new table, generic mutable entity or duplicate equipment state is introduced.

## Runtime consumers

`FOGEquipmentDevelopmentService::Read` reconstructs the original and current models and earned result from the immutable causal chain and exact installed source revisions. Each prior item snapshot must match the result of its own producer, and each development must have its real settled parent action. `ReadBehaviorAtReceipt` reconstructs an original earned grant even after later evolution. The development projection exposes the complete original model / transformation / recipe source closure; the equipment profile retains its native ability/passive/resource closure.

Attachment checks, current equipment function projection, actual combat-use capture and later practice all gate earned profiles through these item-specific receipts. New effective-kit admission retains the exact model and the item's latest development receipt in addition to each function's activation receipt and sources. `ReadModelAtAdmission` follows that saved model witness through the real individual history, including when the current item has changed models. It does not reinterpret an old grant using today's `DefinitionId`. Legacy tick-only admissions remain readable when the model is unambiguous; a transformation at the identical tick requires the missing exact receipt witness rather than an invented event order. Current use still requires the actual worn, available, usable item and its ordinary constitution/affinity/proficiency conditions.

An equipped mutation retains the existing before/after maximum-HP transition, adds no free healing, requires the wearer to be outside a committed encounter, and resolves the resulting native kit before committing. Incompatible attachment or skill composition rolls back the recipe together with its costs, inputs and development receipts.

An actual `UOGCanonicalCharacterPresentation` also observes the Core's committed model-changing object-action receipts. It resolves the exact affected item and wearer, skips an already current projection, and refreshes through the existing current-`DefinitionId` visual selector. This covers background work as well as explicit inventory confirmation. Target meshes and materials use the existing authenticated optional-asset source holds, keyed by package and asset path. Missing or incompatible target assets retain the previous physical presentation and its source holds with an explicit asset status; no replacement asset, attachment, or unequip is invented.

## Practice from an independent projectile

An equipment practice rule can explicitly include `combat.world_projectile_contact` in `SourceEventTypes`. Existing `combat.turn_action_resolved` and `combat.world_impact_resolved` rules keep their original meaning. Launch, retirement, obstruction, unpaid contact, dodge and field interception do not earn this practice. A contact must carry the native producer's `accepted_body_contact` proof, which is set only after the existing projectile executor records an accepted impact on the actual body.

`CaptureProjectileUse` runs at the actual launch frontier, after preceding field observations and reactions. It captures the original wearer's usable equipment, then retains only profiles that explicitly support delayed contact for the accepted skill. The launch receipt's `projectile_equipment_use` has schema `noworld.projectile_equipment_use.v1`: original battle/cast/projectile/step identity, accepted version and native ability key, exact launch sequence and clocks, original wearer identity and form, and individual item rows. Each row retains the immutable `ItemId`, model and creation tick, exact model-development receipt, original binding/rank/quality, earned profile receipts, complete applicable practice contracts and exact installed source provenance.

At impact the service reads the unique indexed `combat.world_projectile_launched` receipt for that projectile. It matches the original cast, step, source, accepted version, ability key, launch sequence, lifetime and trajectory, and proves that launch is an ancestor in the accepted contact's actual combat receipt chain. It does not use the equipment worn at impact. The original item's model is reconstructed at its saved launch admission; a later model, equipment transfer, form change or source death does not redirect credit to a different item or person. Any current-state restriction belongs in the authored practice requirements.

The existing `RequirementsJson` runs at the actual impact tick. Its ordinary `item` binding still identifies the original physical item. Alongside the actual contact facts it receives `projectile_launch` (the immutable launch payload), `launch_equipment` (that original item row), `projectile_launch_event_id` and `launch_world_tick_exact`. The previously authored affinity/proficiency gains and grade thresholds execute through the existing records in the owning combat transaction; no generic delayed award or numerical multiplier is introduced.

The deterministic practice claim includes battle, projectile (and therefore its original cast/step), item, profile and rule. Replaying another receipt cannot earn that step twice. Multiple worn copies retain per-item affinity and the existing one-profile/rule proficiency credit for that contact; suppressed duplicate proficiency rows name the actual first credit. `equipment.practice_applied` retains the launch and contact receipts, exact physical use, source revision, before/after values and grade witnesses. Proficiency recovery verifies this immutable causality and the authored delta. It does not re-run old eligibility or traverse later item evolution, so a later evolution can lawfully cite its earlier practice without creating a verification cycle.

Encounter source retention includes every captured practice profile and its actual model/development dependencies, including profiles that grant no kit skill and launches whose flights have already retired. New launch dependencies are retained in the same transaction and enter the encounter's existing source closure only on commit. Missing or changed original source revisions remain an explicit dependency. Legacy launch captures without this exact delayed-practice proof cannot acquire newly installed contact awards retroactively; unrelated legacy flights retain their previous behavior.

This source implementation has not been compiled or run through tests; those activities are excluded from the current production-engine task.
