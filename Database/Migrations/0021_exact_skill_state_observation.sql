-- A learned tick proves acquisition, not when the current state was observed.
-- Do not populate a fabricated state observation for imported/legacy skills.
ALTER TABLE entity_skills ADD COLUMN state_observed_world_tick INTEGER
    CHECK(state_observed_world_tick IS NULL OR (typeof(state_observed_world_tick)='integer'
    AND state_observed_world_tick >= learned_world_tick AND state_observed_world_tick >= 0));
