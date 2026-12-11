-- Migration 0017: preserve destroyed/absorbed Core rows alongside one live successor.
-- The migration caller holds one transaction, with foreign key enforcement ON.
-- Stage all inbound relations first. Removing original child tables in dependency order
-- prevents SQLite's implicit DROP delete from cascading into retained history.
-- Staging stays on disk in the same transaction so large worlds do not depend on temp_store RAM.
CREATE TABLE m0017_domain_core_lineage AS SELECT * FROM domain_core_lineage;
CREATE TABLE m0017_domain_core_fusions AS SELECT * FROM domain_core_fusions;
CREATE TABLE m0017_domain_core_concepts AS SELECT * FROM domain_core_concepts;
CREATE TABLE m0017_territory_domain_state AS SELECT * FROM territory_domain_state;
CREATE TABLE m0017_domain_core_aspects AS SELECT * FROM domain_core_aspects;
DROP TABLE domain_core_lineage;
DROP TABLE domain_core_fusions;
DROP TABLE domain_core_concepts;
DROP TABLE territory_domain_state;
DROP TABLE domain_core_aspects;

CREATE TABLE domain_cores_0017 (
    core_entity_id              TEXT PRIMARY KEY,
    territory_entity_id         TEXT NOT NULL,
    controller_ruler_entity_id  TEXT,
    lifecycle                   INTEGER NOT NULL,
    durability_sig              INTEGER NOT NULL DEFAULT 0,
    durability_exp              INTEGER NOT NULL DEFAULT 0,
    max_durability_sig          INTEGER NOT NULL DEFAULT 0,
    max_durability_exp          INTEGER NOT NULL DEFAULT 0,
    durability_exact            TEXT NOT NULL DEFAULT '',
    max_durability_exact        TEXT NOT NULL DEFAULT '',
    FOREIGN KEY(core_entity_id) REFERENCES entities(id),
    FOREIGN KEY(territory_entity_id) REFERENCES territories(territory_entity_id),
    FOREIGN KEY(controller_ruler_entity_id) REFERENCES entities(id)
);
INSERT INTO domain_cores_0017 SELECT * FROM domain_cores;
DROP TABLE domain_cores;
ALTER TABLE domain_cores_0017 RENAME TO domain_cores;
CREATE UNIQUE INDEX idx_one_live_domain_core_per_territory
    ON domain_cores(territory_entity_id) WHERE lifecycle IN (0,1);
CREATE INDEX idx_domain_core_territory_history ON domain_cores(territory_entity_id);

CREATE TABLE IF NOT EXISTS domain_core_aspects (
    core_entity_id      TEXT NOT NULL,
    aspect_content_id   TEXT NOT NULL,
    grade               INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(core_entity_id, aspect_content_id),
    FOREIGN KEY(core_entity_id) REFERENCES domain_cores(core_entity_id) ON DELETE CASCADE
);

CREATE TABLE IF NOT EXISTS territory_domain_state (
    territory_entity_id TEXT PRIMARY KEY,
    active_core_entity_id TEXT,
    domain_state TEXT NOT NULL DEFAULT 'none',
    heart_lost_world_tick INTEGER,
    ruin_started_world_tick INTEGER,
    reconstitution_project_entity_id TEXT,
    state_json TEXT NOT NULL DEFAULT '{}',
    FOREIGN KEY(territory_entity_id)
        REFERENCES territories(territory_entity_id),
    FOREIGN KEY(active_core_entity_id)
        REFERENCES domain_cores(core_entity_id),
    FOREIGN KEY(reconstitution_project_entity_id)
        REFERENCES projects(project_entity_id)
);

CREATE INDEX IF NOT EXISTS idx_territory_domain_active_core
    ON territory_domain_state(active_core_entity_id);

CREATE TABLE IF NOT EXISTS domain_core_concepts (
    core_entity_id TEXT NOT NULL,
    concept_content_id TEXT NOT NULL,
    grade INTEGER NOT NULL DEFAULT 0,
    origin_source_core_entity_id TEXT,
    synthesis_rule_content_id TEXT,
    state_json TEXT NOT NULL DEFAULT '{}',
    PRIMARY KEY(core_entity_id, concept_content_id),
    FOREIGN KEY(core_entity_id)
        REFERENCES domain_cores(core_entity_id) ON DELETE CASCADE,
    FOREIGN KEY(origin_source_core_entity_id)
        REFERENCES domain_cores(core_entity_id)
);

CREATE INDEX IF NOT EXISTS idx_domain_core_concepts_origin
    ON domain_core_concepts(origin_source_core_entity_id);

CREATE TABLE IF NOT EXISTS domain_core_fusions (
    fusion_entity_id TEXT PRIMARY KEY,
    result_core_entity_id TEXT NOT NULL,
    absorber_core_entity_id TEXT NOT NULL,
    absorbed_core_entity_id TEXT NOT NULL,
    fusion_world_tick INTEGER NOT NULL,
    sequence_ordinal INTEGER NOT NULL CHECK (sequence_ordinal >= 0),
    synthesis_rule_content_id TEXT,
    outcome_kind TEXT NOT NULL,
    resolution_seed INTEGER NOT NULL DEFAULT 0,
    instability_state_json TEXT NOT NULL DEFAULT '{}',
    FOREIGN KEY(fusion_entity_id) REFERENCES entities(id),
    FOREIGN KEY(result_core_entity_id) REFERENCES domain_cores(core_entity_id),
    FOREIGN KEY(absorber_core_entity_id) REFERENCES domain_cores(core_entity_id),
    FOREIGN KEY(absorbed_core_entity_id) REFERENCES domain_cores(core_entity_id),
    UNIQUE(result_core_entity_id, sequence_ordinal)
);

CREATE INDEX IF NOT EXISTS idx_domain_core_fusions_absorber
    ON domain_core_fusions(absorber_core_entity_id, fusion_world_tick);

CREATE INDEX IF NOT EXISTS idx_domain_core_fusions_absorbed
    ON domain_core_fusions(absorbed_core_entity_id, fusion_world_tick);

CREATE TABLE IF NOT EXISTS domain_core_lineage (
    result_core_entity_id TEXT NOT NULL,
    source_core_entity_id TEXT NOT NULL,
    fusion_entity_id TEXT NOT NULL,
    lineage_role TEXT NOT NULL,
    PRIMARY KEY(
        result_core_entity_id,
        source_core_entity_id,
        fusion_entity_id),
    FOREIGN KEY(result_core_entity_id)
        REFERENCES domain_cores(core_entity_id),
    FOREIGN KEY(source_core_entity_id)
        REFERENCES domain_cores(core_entity_id),
    FOREIGN KEY(fusion_entity_id)
        REFERENCES domain_core_fusions(fusion_entity_id)
        ON DELETE CASCADE
);

CREATE INDEX IF NOT EXISTS idx_domain_core_lineage_source
    ON domain_core_lineage(source_core_entity_id);

INSERT INTO domain_core_aspects SELECT * FROM m0017_domain_core_aspects;
INSERT INTO territory_domain_state SELECT * FROM m0017_territory_domain_state;
INSERT INTO domain_core_concepts SELECT * FROM m0017_domain_core_concepts;
INSERT INTO domain_core_fusions SELECT * FROM m0017_domain_core_fusions;
INSERT INTO domain_core_lineage SELECT * FROM m0017_domain_core_lineage;
DROP TABLE m0017_domain_core_lineage;
DROP TABLE m0017_domain_core_fusions;
DROP TABLE m0017_domain_core_concepts;
DROP TABLE m0017_territory_domain_state;
DROP TABLE m0017_domain_core_aspects;

CREATE TRIGGER validate_terminal_domain_core_update
    BEFORE UPDATE OF territory_entity_id, lifecycle ON domain_cores
    WHEN OLD.lifecycle IN (2,3) AND
         (NEW.territory_entity_id IS NOT OLD.territory_entity_id OR NEW.lifecycle IS NOT OLD.lifecycle)
         AND NOT (OLD.lifecycle = 2 AND NEW.lifecycle = 1
             AND NEW.territory_entity_id IS OLD.territory_entity_id
             AND EXISTS (SELECT 1 FROM territory_domain_state ds
                 JOIN projects p ON p.project_entity_id = ds.reconstitution_project_entity_id
                 WHERE ds.territory_entity_id = OLD.territory_entity_id
                   AND lower(ds.domain_state) = 'reconstituting' AND p.status = 2))
    BEGIN SELECT RAISE(ABORT, 'Retained terminal Domain Core history cannot be rewritten'); END;
CREATE TRIGGER validate_terminal_domain_core_delete
    BEFORE DELETE ON domain_cores WHEN OLD.lifecycle IN (2,3)
    BEGIN SELECT RAISE(ABORT, 'Retained terminal Domain Core history cannot be deleted'); END;
