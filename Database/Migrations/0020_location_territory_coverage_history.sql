-- Legacy latest coverage remains readable; do not fabricate historical observations.
ALTER TABLE location_territories ADD COLUMN coverage_observed_world_tick INTEGER
    CHECK(coverage_observed_world_tick IS NULL OR (typeof(coverage_observed_world_tick)='integer' AND coverage_observed_world_tick>=0));
ALTER TABLE location_territories ADD COLUMN coverage_legacy_precedes_history INTEGER NOT NULL DEFAULT 0
    CHECK(coverage_legacy_precedes_history IN (0,1));
-- Distinguish derived root publication from separately authored associations.
-- Imported rows cannot prove which path issued them.
ALTER TABLE location_territories ADD COLUMN coverage_origin INTEGER NOT NULL DEFAULT 0
    CHECK(coverage_origin IN (0,1,2));

CREATE TABLE location_territory_coverage_history (
    location_entity_id TEXT NOT NULL,
    territory_entity_id TEXT NOT NULL,
    effective_world_tick INTEGER NOT NULL CHECK(typeof(effective_world_tick)='integer' AND effective_world_tick>=0),
    relation_kind TEXT NOT NULL,
    coverage_bps INTEGER NOT NULL CHECK(typeof(coverage_bps)='integer' AND coverage_bps BETWEEN 0 AND 10000),
    PRIMARY KEY(location_entity_id,territory_entity_id,effective_world_tick),
    FOREIGN KEY(location_entity_id,territory_entity_id) REFERENCES location_territories(location_entity_id,territory_entity_id)
);

CREATE TRIGGER record_location_territory_coverage_insert AFTER INSERT ON location_territories
WHEN NEW.coverage_observed_world_tick IS NOT NULL
BEGIN
    INSERT INTO location_territory_coverage_history
    VALUES(NEW.location_entity_id,NEW.territory_entity_id,NEW.coverage_observed_world_tick,NEW.relation_kind,NEW.coverage_bps);
END;

CREATE TRIGGER record_location_territory_coverage_update AFTER UPDATE ON location_territories
WHEN NEW.coverage_observed_world_tick IS NOT NULL AND (
    NEW.coverage_observed_world_tick IS NOT OLD.coverage_observed_world_tick OR
    NEW.relation_kind IS NOT OLD.relation_kind OR NEW.coverage_bps IS NOT OLD.coverage_bps)
BEGIN
    INSERT INTO location_territory_coverage_history
    VALUES(NEW.location_entity_id,NEW.territory_entity_id,NEW.coverage_observed_world_tick,NEW.relation_kind,NEW.coverage_bps)
    ON CONFLICT(location_entity_id,territory_entity_id,effective_world_tick) DO UPDATE SET
    relation_kind=excluded.relation_kind,coverage_bps=excluded.coverage_bps;
END;
