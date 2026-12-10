-- The native 0015 data transform canonicalizes each legacy scientific pair
-- and persists its exact text. All changes run in the migration transaction.
ALTER TABLE domain_cores ADD COLUMN durability_exact TEXT NOT NULL DEFAULT '';
ALTER TABLE domain_cores ADD COLUMN max_durability_exact TEXT NOT NULL DEFAULT '';
