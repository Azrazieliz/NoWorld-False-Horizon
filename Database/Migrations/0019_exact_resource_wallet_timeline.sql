-- Existing balances have no recoverable mutation timestamp.
ALTER TABLE resource_balances ADD COLUMN updated_world_tick INTEGER
    CHECK(updated_world_tick IS NULL OR (typeof(updated_world_tick) = 'integer' AND updated_world_tick >= 0));
