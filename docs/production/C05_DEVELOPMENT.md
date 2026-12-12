# Campaign 05 live development

Character advancement rules can opt in with `bAllowLiveDevelopment` for Factor, Class, Rank, Route, Form and constitution operations without external effects. OGGameCoreKitMutationBoundary checks settled contacts, source deliveries, the actual combat receipt and the admitted Rank rules. OGCharacterAdvancementService validates a detached encounter and as-of body on both sides of the same cost and advancement transaction. The receipt retains exact life, vitality, capabilities and Rank. The action/recovery baseline reprojects Rank, and native synchronization publishes Rank-only changes. Existing constitution consumers read the committed capabilities.

Automatic changes incompatible with this body roll back to the nested savepoint and retain the original opportunity for another encounter boundary. Changes to active Version, rig, collision, slots, base stats or equipment models still require further integration. No build or native qualification performed.
