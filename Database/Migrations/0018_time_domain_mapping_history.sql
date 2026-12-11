-- Capture a legacy mapping at the saved clock frontier, not retroactively at Domain birth.
CREATE TABLE time_domain_mapping_history (
    time_domain_entity_id TEXT NOT NULL REFERENCES time_domains(time_domain_entity_id),
    effective_world_tick INTEGER NOT NULL CHECK(typeof(effective_world_tick)='integer' AND effective_world_tick>=0),
    parent_time_domain_entity_id TEXT REFERENCES time_domains(time_domain_entity_id),
    rate_numerator INTEGER NOT NULL CHECK(typeof(rate_numerator)='integer' AND rate_numerator>0),
    rate_denominator INTEGER NOT NULL CHECK(typeof(rate_denominator)='integer' AND rate_denominator>0),
    parent_epoch_tick INTEGER NOT NULL CHECK(typeof(parent_epoch_tick)='integer'),
    local_epoch_tick INTEGER NOT NULL CHECK(typeof(local_epoch_tick)='integer'),
    calendar_content_id TEXT,
    PRIMARY KEY (time_domain_entity_id,effective_world_tick)
);
-- The native migration binds the validated canonical clock observation to
-- the copy statement; bare SQL never assumes a historical point in time.
