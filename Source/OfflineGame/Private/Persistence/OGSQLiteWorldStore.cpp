#include "Persistence/OGSQLiteWorldStore.h"

#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "OfflineGame.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "sqlite/sqlite3.h"
#include "Persistence/OGSQLiteExactInteger.h"
#include "Persistence/OGSQLiteMigrationLedger.h"

namespace
{
struct FOGMigrationDefinition
{
    int32 Version;
    const TCHAR* Name;
    const TCHAR* Sql;
    TFunction<bool(FOGSQLiteWorldStore&, FString&)> DataTransform;
    TFunction<bool(FOGSQLiteWorldStore&, FString&)> Validate;
};

static const TCHAR* Migration0001Sql =
    TEXT("CREATE TABLE IF NOT EXISTS entities (")
    TEXT("id TEXT PRIMARY KEY,")
    TEXT("kind TEXT NOT NULL,")
    TEXT("created_world_tick INTEGER NOT NULL DEFAULT 0,")
    TEXT("retired_world_tick INTEGER,")
    TEXT("revision INTEGER NOT NULL DEFAULT 0,")
    TEXT("state_json TEXT NOT NULL DEFAULT '{}');")
    TEXT("CREATE INDEX IF NOT EXISTS idx_entities_kind ON entities(kind);")
    TEXT("CREATE TABLE IF NOT EXISTS world_events (")
    TEXT("event_id TEXT PRIMARY KEY,")
    TEXT("event_type TEXT NOT NULL,")
    TEXT("world_tick INTEGER NOT NULL,")
    TEXT("primary_entity_id TEXT,")
    TEXT("related_entities_json TEXT NOT NULL DEFAULT '[]',")
    TEXT("payload_json TEXT NOT NULL DEFAULT '{}',")
    TEXT("chronicle_eligible INTEGER NOT NULL DEFAULT 0 CHECK (chronicle_eligible IN (0,1)),")
    TEXT("FOREIGN KEY(primary_entity_id) REFERENCES entities(id));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_world_events_tick ON world_events(world_tick);")
    TEXT("CREATE INDEX IF NOT EXISTS idx_world_events_primary ON world_events(primary_entity_id, world_tick);")
    TEXT("CREATE TABLE IF NOT EXISTS knowledge_facts (")
    TEXT("owner_entity_id TEXT NOT NULL,")
    TEXT("fact_key TEXT NOT NULL,")
    TEXT("subject_entity_id TEXT NOT NULL DEFAULT '',")
    TEXT("value_json TEXT NOT NULL DEFAULT '{}',")
    TEXT("learned_world_tick INTEGER NOT NULL,")
    TEXT("updated_world_tick INTEGER NOT NULL,")
    TEXT("PRIMARY KEY(owner_entity_id, fact_key, subject_entity_id),")
    TEXT("FOREIGN KEY(owner_entity_id) REFERENCES entities(id));")
    TEXT("CREATE TABLE IF NOT EXISTS content_packages (")
    TEXT("package_id TEXT PRIMARY KEY,")
    TEXT("version INTEGER NOT NULL,")
    TEXT("content_hash TEXT NOT NULL,")
    TEXT("installed INTEGER NOT NULL DEFAULT 0 CHECK (installed IN (0,1)),")
    TEXT("validated INTEGER NOT NULL DEFAULT 0 CHECK (validated IN (0,1)),")
    TEXT("activated INTEGER NOT NULL DEFAULT 0 CHECK (activated IN (0,1)),")
    TEXT("manifest_json TEXT NOT NULL DEFAULT '{}');");

static const TCHAR* Migration0002Sql =
    TEXT("CREATE TABLE IF NOT EXISTS character_manifestations (")
    TEXT("manifestation_entity_id TEXT PRIMARY KEY,")
    TEXT("owning_ruler_entity_id TEXT NOT NULL,")
    TEXT("identity_content_id TEXT NOT NULL,")
    TEXT("active_version_content_id TEXT NOT NULL,")
    TEXT("level INTEGER NOT NULL DEFAULT 1 CHECK (level >= 1),")
    TEXT("current_rarity TEXT NOT NULL DEFAULT '',")
    TEXT("progression_state_json TEXT NOT NULL DEFAULT '{}',")
    TEXT("FOREIGN KEY(manifestation_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(owning_ruler_entity_id) REFERENCES entities(id));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_character_manifestations_owner ")
    TEXT("ON character_manifestations(owning_ruler_entity_id);")
    TEXT("CREATE INDEX IF NOT EXISTS idx_character_manifestations_identity ")
    TEXT("ON character_manifestations(identity_content_id);");

static const TCHAR* Migration0003Sql =
    TEXT("CREATE TABLE IF NOT EXISTS locations (")
    TEXT("location_entity_id TEXT PRIMARY KEY,")
    TEXT("parent_location_entity_id TEXT,")
    TEXT("kind TEXT NOT NULL,")
    TEXT("territory_entity_id TEXT,")
    TEXT("physically_accessible INTEGER NOT NULL DEFAULT 1 CHECK (physically_accessible IN (0,1)),")
    TEXT("FOREIGN KEY(location_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(parent_location_entity_id) REFERENCES locations(location_entity_id),")
    TEXT("FOREIGN KEY(territory_entity_id) REFERENCES entities(id));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_locations_parent ON locations(parent_location_entity_id);")
    TEXT("CREATE INDEX IF NOT EXISTS idx_locations_territory ON locations(territory_entity_id);")
    TEXT("CREATE TABLE IF NOT EXISTS world_presence (")
    TEXT("entity_id TEXT PRIMARY KEY,")
    TEXT("location_entity_id TEXT NOT NULL,")
    TEXT("local_x REAL NOT NULL DEFAULT 0,")
    TEXT("local_y REAL NOT NULL DEFAULT 0,")
    TEXT("local_z REAL NOT NULL DEFAULT 0,")
    TEXT("movement_context TEXT NOT NULL DEFAULT '',")
    TEXT("updated_world_tick INTEGER NOT NULL DEFAULT 0,")
    TEXT("FOREIGN KEY(entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(location_entity_id) REFERENCES locations(location_entity_id));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_world_presence_location ON world_presence(location_entity_id);")
    TEXT("CREATE INDEX IF NOT EXISTS idx_knowledge_subject ON knowledge_facts(subject_entity_id, fact_key);");

static const TCHAR* Migration0004Sql =
    TEXT("CREATE TABLE IF NOT EXISTS territories (")
    TEXT("territory_entity_id TEXT PRIMARY KEY,")
    TEXT("ruler_entity_id TEXT,")
    TEXT("root_location_entity_id TEXT NOT NULL,")
    TEXT("is_main INTEGER NOT NULL DEFAULT 0 CHECK (is_main IN (0,1)),")
    TEXT("population INTEGER NOT NULL DEFAULT 0 CHECK (population >= 0),")
    TEXT("control_state TEXT NOT NULL DEFAULT 'controlled',")
    TEXT("FOREIGN KEY(territory_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(ruler_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(root_location_entity_id) REFERENCES locations(location_entity_id));")
    TEXT("CREATE UNIQUE INDEX IF NOT EXISTS idx_main_territory_per_ruler ")
    TEXT("ON territories(ruler_entity_id) WHERE is_main = 1 AND ruler_entity_id IS NOT NULL;")
    TEXT("CREATE INDEX IF NOT EXISTS idx_territories_location ON territories(root_location_entity_id);")
    TEXT("CREATE TABLE IF NOT EXISTS domain_cores (")
    TEXT("core_entity_id TEXT PRIMARY KEY,")
    TEXT("territory_entity_id TEXT NOT NULL UNIQUE,")
    TEXT("controller_ruler_entity_id TEXT,")
    TEXT("lifecycle INTEGER NOT NULL,")
    TEXT("durability_sig INTEGER NOT NULL DEFAULT 0,")
    TEXT("durability_exp INTEGER NOT NULL DEFAULT 0,")
    TEXT("max_durability_sig INTEGER NOT NULL DEFAULT 0,")
    TEXT("max_durability_exp INTEGER NOT NULL DEFAULT 0,")
    TEXT("FOREIGN KEY(core_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(territory_entity_id) REFERENCES territories(territory_entity_id),")
    TEXT("FOREIGN KEY(controller_ruler_entity_id) REFERENCES entities(id));")
    TEXT("CREATE TABLE IF NOT EXISTS domain_core_aspects (")
    TEXT("core_entity_id TEXT NOT NULL,")
    TEXT("aspect_content_id TEXT NOT NULL,")
    TEXT("grade INTEGER NOT NULL DEFAULT 0,")
    TEXT("PRIMARY KEY(core_entity_id, aspect_content_id),")
    TEXT("FOREIGN KEY(core_entity_id) REFERENCES domain_cores(core_entity_id) ON DELETE CASCADE);")
    TEXT("CREATE TABLE IF NOT EXISTS resource_balances (")
    TEXT("owner_entity_id TEXT NOT NULL,")
    TEXT("resource_content_id TEXT NOT NULL,")
    TEXT("amount INTEGER NOT NULL DEFAULT 0 CHECK (amount >= 0),")
    TEXT("PRIMARY KEY(owner_entity_id, resource_content_id),")
    TEXT("FOREIGN KEY(owner_entity_id) REFERENCES entities(id));")
    TEXT("CREATE TABLE IF NOT EXISTS projects (")
    TEXT("project_entity_id TEXT PRIMARY KEY,")
    TEXT("owner_entity_id TEXT NOT NULL,")
    TEXT("location_entity_id TEXT NOT NULL,")
    TEXT("project_type_content_id TEXT NOT NULL,")
    TEXT("status INTEGER NOT NULL,")
    TEXT("start_world_tick INTEGER NOT NULL,")
    TEXT("resolve_world_tick INTEGER NOT NULL,")
    TEXT("progress_bps INTEGER NOT NULL DEFAULT 0 CHECK (progress_bps BETWEEN 0 AND 10000),")
    TEXT("payload_json TEXT NOT NULL DEFAULT '{}',")
    TEXT("FOREIGN KEY(project_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(owner_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(location_entity_id) REFERENCES locations(location_entity_id));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_projects_owner_status ON projects(owner_entity_id, status);")
    TEXT("CREATE INDEX IF NOT EXISTS idx_projects_location ON projects(location_entity_id);");

static const TCHAR* Migration0005Sql =
    TEXT("CREATE TABLE IF NOT EXISTS dispatches (")
    TEXT("dispatch_entity_id TEXT PRIMARY KEY,")
    TEXT("owner_entity_id TEXT NOT NULL,")
    TEXT("target_entity_id TEXT,")
    TEXT("dispatch_type INTEGER NOT NULL,")
    TEXT("status INTEGER NOT NULL,")
    TEXT("start_world_tick INTEGER NOT NULL,")
    TEXT("resolve_world_tick INTEGER NOT NULL,")
    TEXT("risk_bps INTEGER NOT NULL DEFAULT 0 CHECK (risk_bps BETWEEN 0 AND 10000),")
    TEXT("resolution_seed INTEGER NOT NULL DEFAULT 0,")
    TEXT("result_json TEXT NOT NULL DEFAULT '{}',")
    TEXT("FOREIGN KEY(dispatch_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(owner_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(target_entity_id) REFERENCES entities(id));")
    TEXT("CREATE TABLE IF NOT EXISTS dispatch_participants (")
    TEXT("dispatch_entity_id TEXT NOT NULL,")
    TEXT("participant_entity_id TEXT NOT NULL,")
    TEXT("ordinal INTEGER NOT NULL,")
    TEXT("PRIMARY KEY(dispatch_entity_id, participant_entity_id),")
    TEXT("FOREIGN KEY(dispatch_entity_id) REFERENCES dispatches(dispatch_entity_id) ON DELETE CASCADE,")
    TEXT("FOREIGN KEY(participant_entity_id) REFERENCES entities(id));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_dispatch_owner_status ON dispatches(owner_entity_id, status);")
    TEXT("CREATE TABLE IF NOT EXISTS factions (")
    TEXT("faction_entity_id TEXT PRIMARY KEY,")
    TEXT("leader_ruler_entity_id TEXT,")
    TEXT("kind TEXT NOT NULL,")
    TEXT("population INTEGER NOT NULL DEFAULT 0 CHECK (population >= 0),")
    TEXT("FOREIGN KEY(faction_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(leader_ruler_entity_id) REFERENCES entities(id));")
    TEXT("CREATE TABLE IF NOT EXISTS faction_links (")
    TEXT("source_faction_entity_id TEXT NOT NULL,")
    TEXT("target_faction_entity_id TEXT NOT NULL,")
    TEXT("link_type INTEGER NOT NULL,")
    TEXT("active INTEGER NOT NULL DEFAULT 1 CHECK (active IN (0,1)),")
    TEXT("updated_world_tick INTEGER NOT NULL DEFAULT 0,")
    TEXT("PRIMARY KEY(source_faction_entity_id, target_faction_entity_id, link_type),")
    TEXT("FOREIGN KEY(source_faction_entity_id) REFERENCES factions(faction_entity_id),")
    TEXT("FOREIGN KEY(target_faction_entity_id) REFERENCES factions(faction_entity_id));")
    TEXT("CREATE TABLE IF NOT EXISTS armies (")
    TEXT("army_entity_id TEXT PRIMARY KEY,")
    TEXT("faction_entity_id TEXT NOT NULL,")
    TEXT("location_entity_id TEXT NOT NULL,")
    TEXT("headcount INTEGER NOT NULL DEFAULT 0 CHECK (headcount >= 0),")
    TEXT("power_sig INTEGER NOT NULL DEFAULT 0,")
    TEXT("power_exp INTEGER NOT NULL DEFAULT 0,")
    TEXT("state TEXT NOT NULL DEFAULT 'ready',")
    TEXT("FOREIGN KEY(army_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(faction_entity_id) REFERENCES factions(faction_entity_id),")
    TEXT("FOREIGN KEY(location_entity_id) REFERENCES locations(location_entity_id));")
    TEXT("CREATE TABLE IF NOT EXISTS army_commanders (")
    TEXT("army_entity_id TEXT NOT NULL,")
    TEXT("commander_entity_id TEXT NOT NULL,")
    TEXT("ordinal INTEGER NOT NULL,")
    TEXT("PRIMARY KEY(army_entity_id, commander_entity_id),")
    TEXT("FOREIGN KEY(army_entity_id) REFERENCES armies(army_entity_id) ON DELETE CASCADE,")
    TEXT("FOREIGN KEY(commander_entity_id) REFERENCES entities(id));")
    TEXT("CREATE TABLE IF NOT EXISTS wars (")
    TEXT("war_entity_id TEXT PRIMARY KEY,")
    TEXT("status INTEGER NOT NULL,")
    TEXT("objective_type TEXT NOT NULL,")
    TEXT("objective_target_entity_id TEXT,")
    TEXT("start_world_tick INTEGER NOT NULL,")
    TEXT("end_world_tick INTEGER NOT NULL DEFAULT 0,")
    TEXT("resolution_json TEXT NOT NULL DEFAULT '{}',")
    TEXT("FOREIGN KEY(war_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(objective_target_entity_id) REFERENCES entities(id));")
    TEXT("CREATE TABLE IF NOT EXISTS war_participants (")
    TEXT("war_entity_id TEXT NOT NULL,")
    TEXT("faction_entity_id TEXT NOT NULL,")
    TEXT("side_index INTEGER NOT NULL,")
    TEXT("primary_participant INTEGER NOT NULL DEFAULT 1 CHECK (primary_participant IN (0,1)),")
    TEXT("PRIMARY KEY(war_entity_id, faction_entity_id),")
    TEXT("FOREIGN KEY(war_entity_id) REFERENCES wars(war_entity_id) ON DELETE CASCADE,")
    TEXT("FOREIGN KEY(faction_entity_id) REFERENCES factions(faction_entity_id));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_wars_status ON wars(status);");

static const TCHAR* Migration0006Sql =
    TEXT("ALTER TABLE character_manifestations ")
    TEXT("ADD COLUMN duplicate_acquisition_count INTEGER NOT NULL DEFAULT 0 ")
    TEXT("CHECK (duplicate_acquisition_count >= 0);")
    TEXT("CREATE TABLE IF NOT EXISTS gacha_states (")
    TEXT("ruler_entity_id TEXT NOT NULL,")
    TEXT("pity_category TEXT NOT NULL,")
    TEXT("pulls_since_top_rarity INTEGER NOT NULL DEFAULT 0 CHECK (pulls_since_top_rarity >= 0),")
    TEXT("featured_guaranteed INTEGER NOT NULL DEFAULT 0 CHECK (featured_guaranteed IN (0,1)),")
    TEXT("total_pulls INTEGER NOT NULL DEFAULT 0 CHECK (total_pulls >= 0),")
    TEXT("updated_world_tick INTEGER NOT NULL DEFAULT 0,")
    TEXT("PRIMARY KEY(ruler_entity_id, pity_category),")
    TEXT("FOREIGN KEY(ruler_entity_id) REFERENCES entities(id));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_gacha_states_ruler ON gacha_states(ruler_entity_id);");

static const TCHAR* Migration0007Sql =
    TEXT("ALTER TABLE character_manifestations ADD COLUMN acquisition_world_tick INTEGER NOT NULL DEFAULT 0;")
    TEXT("ALTER TABLE character_manifestations ADD COLUMN acquisition_ordinal INTEGER NOT NULL DEFAULT 0 CHECK (acquisition_ordinal >= 0);")
    TEXT("ALTER TABLE character_manifestations ADD COLUMN origin_pull_event_id TEXT;")
    TEXT("ALTER TABLE character_manifestations ADD COLUMN world_mode_anchor_territory_id TEXT;")
    TEXT("ALTER TABLE character_manifestations ADD COLUMN world_mode_anchor_tick INTEGER;")
    TEXT("ALTER TABLE character_manifestations ADD COLUMN lifecycle_state TEXT NOT NULL DEFAULT 'active';")
    TEXT("ALTER TABLE character_manifestations ADD COLUMN build_label TEXT NOT NULL DEFAULT '';")
    TEXT("CREATE INDEX IF NOT EXISTS idx_manifestations_owner_identity ")
    TEXT("ON character_manifestations(owning_ruler_entity_id, identity_content_id);")
    TEXT("CREATE INDEX IF NOT EXISTS idx_manifestations_owner_identity_ordinal ")
    TEXT("ON character_manifestations(owning_ruler_entity_id, identity_content_id, acquisition_ordinal);")
    TEXT("CREATE INDEX IF NOT EXISTS idx_manifestations_anchor ")
    TEXT("ON character_manifestations(world_mode_anchor_territory_id);");

static const TCHAR* Migration0008Sql =
    TEXT("CREATE TABLE IF NOT EXISTS location_territories (")
    TEXT("location_entity_id TEXT NOT NULL,")
    TEXT("territory_entity_id TEXT NOT NULL,")
    TEXT("relation_kind TEXT NOT NULL DEFAULT 'contained',")
    TEXT("coverage_bps INTEGER NOT NULL DEFAULT 10000 CHECK (coverage_bps BETWEEN 0 AND 10000),")
    TEXT("PRIMARY KEY(location_entity_id, territory_entity_id),")
    TEXT("FOREIGN KEY(location_entity_id) REFERENCES locations(location_entity_id),")
    TEXT("FOREIGN KEY(territory_entity_id) REFERENCES territories(territory_entity_id));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_location_territories_territory ")
    TEXT("ON location_territories(territory_entity_id, location_entity_id);")
    TEXT("CREATE TABLE IF NOT EXISTS territory_claims (")
    TEXT("claim_entity_id TEXT PRIMARY KEY,")
    TEXT("territory_entity_id TEXT NOT NULL,")
    TEXT("ruler_entity_id TEXT NOT NULL,")
    TEXT("claim_kind TEXT NOT NULL,")
    TEXT("control_state TEXT NOT NULL,")
    TEXT("control_strength_bps INTEGER NOT NULL DEFAULT 0 CHECK (control_strength_bps BETWEEN 0 AND 10000),")
    TEXT("claim_start_world_tick INTEGER NOT NULL,")
    TEXT("effective_control_start_world_tick INTEGER,")
    TEXT("displaced_world_tick INTEGER,")
    TEXT("reclaim_deadline_world_tick INTEGER,")
    TEXT("updated_world_tick INTEGER NOT NULL,")
    TEXT("state_json TEXT NOT NULL DEFAULT '{}',")
    TEXT("UNIQUE(territory_entity_id, ruler_entity_id),")
    TEXT("FOREIGN KEY(claim_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(territory_entity_id) REFERENCES territories(territory_entity_id),")
    TEXT("FOREIGN KEY(ruler_entity_id) REFERENCES entities(id));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_territory_claims_territory ")
    TEXT("ON territory_claims(territory_entity_id, control_state, updated_world_tick);")
    TEXT("CREATE INDEX IF NOT EXISTS idx_territory_claims_ruler ")
    TEXT("ON territory_claims(ruler_entity_id, control_state, updated_world_tick);")
    TEXT("CREATE TABLE IF NOT EXISTS ruler_sovereignty_state (")
    TEXT("ruler_entity_id TEXT PRIMARY KEY,")
    TEXT("current_title TEXT NOT NULL DEFAULT 'ruler',")
    TEXT("historical_peak_title TEXT NOT NULL DEFAULT 'ruler',")
    TEXT("continuous_control_start_world_tick INTEGER,")
    TEXT("last_effective_control_world_tick INTEGER,")
    TEXT("scope_state_json TEXT NOT NULL DEFAULT '{}',")
    TEXT("updated_world_tick INTEGER NOT NULL,")
    TEXT("FOREIGN KEY(ruler_entity_id) REFERENCES entities(id));")
    TEXT("CREATE TABLE IF NOT EXISTS ruler_gacha_access (")
    TEXT("ruler_entity_id TEXT PRIMARY KEY,")
    TEXT("qualification_start_world_tick INTEGER,")
    TEXT("qualification_suspended_world_tick INTEGER,")
    TEXT("unlocked_world_tick INTEGER,")
    TEXT("permanently_unlocked INTEGER NOT NULL DEFAULT 0 CHECK (permanently_unlocked IN (0,1)),")
    TEXT("updated_world_tick INTEGER NOT NULL,")
    TEXT("FOREIGN KEY(ruler_entity_id) REFERENCES entities(id));");

static const TCHAR* Migration0009Sql =
    TEXT("CREATE TABLE IF NOT EXISTS territory_domain_state (")
    TEXT("territory_entity_id TEXT PRIMARY KEY,")
    TEXT("active_core_entity_id TEXT,")
    TEXT("domain_state TEXT NOT NULL DEFAULT 'none',")
    TEXT("heart_lost_world_tick INTEGER,")
    TEXT("ruin_started_world_tick INTEGER,")
    TEXT("reconstitution_project_entity_id TEXT,")
    TEXT("state_json TEXT NOT NULL DEFAULT '{}',")
    TEXT("FOREIGN KEY(territory_entity_id) REFERENCES territories(territory_entity_id),")
    TEXT("FOREIGN KEY(active_core_entity_id) REFERENCES domain_cores(core_entity_id),")
    TEXT("FOREIGN KEY(reconstitution_project_entity_id) REFERENCES projects(project_entity_id));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_territory_domain_active_core ")
    TEXT("ON territory_domain_state(active_core_entity_id);")
    TEXT("CREATE TABLE IF NOT EXISTS domain_core_concepts (")
    TEXT("core_entity_id TEXT NOT NULL,")
    TEXT("concept_content_id TEXT NOT NULL,")
    TEXT("grade INTEGER NOT NULL DEFAULT 0,")
    TEXT("origin_source_core_entity_id TEXT,")
    TEXT("synthesis_rule_content_id TEXT,")
    TEXT("state_json TEXT NOT NULL DEFAULT '{}',")
    TEXT("PRIMARY KEY(core_entity_id, concept_content_id),")
    TEXT("FOREIGN KEY(core_entity_id) REFERENCES domain_cores(core_entity_id) ON DELETE CASCADE,")
    TEXT("FOREIGN KEY(origin_source_core_entity_id) REFERENCES domain_cores(core_entity_id));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_domain_core_concepts_origin ")
    TEXT("ON domain_core_concepts(origin_source_core_entity_id);")
    TEXT("CREATE TABLE IF NOT EXISTS domain_core_fusions (")
    TEXT("fusion_entity_id TEXT PRIMARY KEY,")
    TEXT("result_core_entity_id TEXT NOT NULL,")
    TEXT("absorber_core_entity_id TEXT NOT NULL,")
    TEXT("absorbed_core_entity_id TEXT NOT NULL,")
    TEXT("fusion_world_tick INTEGER NOT NULL,")
    TEXT("sequence_ordinal INTEGER NOT NULL CHECK (sequence_ordinal >= 0),")
    TEXT("synthesis_rule_content_id TEXT,")
    TEXT("outcome_kind TEXT NOT NULL,")
    TEXT("resolution_seed INTEGER NOT NULL DEFAULT 0,")
    TEXT("instability_state_json TEXT NOT NULL DEFAULT '{}',")
    TEXT("FOREIGN KEY(fusion_entity_id) REFERENCES entities(id),")
    TEXT("FOREIGN KEY(result_core_entity_id) REFERENCES domain_cores(core_entity_id),")
    TEXT("FOREIGN KEY(absorber_core_entity_id) REFERENCES domain_cores(core_entity_id),")
    TEXT("FOREIGN KEY(absorbed_core_entity_id) REFERENCES domain_cores(core_entity_id),")
    TEXT("UNIQUE(result_core_entity_id, sequence_ordinal));")
    TEXT("CREATE INDEX IF NOT EXISTS idx_domain_core_fusions_absorber ")
    TEXT("ON domain_core_fusions(absorber_core_entity_id, fusion_world_tick);")
    TEXT("CREATE INDEX IF NOT EXISTS idx_domain_core_fusions_absorbed ")
    TEXT("ON domain_core_fusions(absorbed_core_entity_id, fusion_world_tick);")
    TEXT("CREATE TABLE IF NOT EXISTS domain_core_lineage (")
    TEXT("result_core_entity_id TEXT NOT NULL,")
    TEXT("source_core_entity_id TEXT NOT NULL,")
    TEXT("fusion_entity_id TEXT NOT NULL,")
    TEXT("lineage_role TEXT NOT NULL,")
    TEXT("PRIMARY KEY(result_core_entity_id, source_core_entity_id, fusion_entity_id),")
    TEXT("FOREIGN KEY(result_core_entity_id) REFERENCES domain_cores(core_entity_id),")
    TEXT("FOREIGN KEY(source_core_entity_id) REFERENCES domain_cores(core_entity_id),")
    TEXT("FOREIGN KEY(fusion_entity_id) REFERENCES domain_core_fusions(fusion_entity_id) ON DELETE CASCADE);")
    TEXT("CREATE INDEX IF NOT EXISTS idx_domain_core_lineage_source ")
    TEXT("ON domain_core_lineage(source_core_entity_id);");

static const TCHAR* Migration0010Sql =
    TEXT("CREATE TABLE IF NOT EXISTS entity_rank_state ( entity_id TEXT PRIMARY KEY, attained_rank_content_id TEXT NOT NULL, attained_level INTEGER NOT NULL CHECK(attained_level BETWEEN 1 AND 100), effective_rank_content_id TEXT, effective_level INTEGER, peak_rank_content_id TEXT NOT NULL, peak_level INTEGER NOT NULL CHECK(peak_level BETWEEN 1 AND 100), updated_world_tick INTEGER NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', CHECK(effective_level IS NULL OR effective_level BETWEEN 1 AND 100), CHECK((effective_rank_content_id IS NULL) = (effective_level IS NULL)), FOREIGN KEY(entity_id) REFERENCES entities(id) ); CREATE TABLE IF NOT EXISTS factor_instances ( factor_instance_id TEXT PRIMARY KEY, owner_entity_id TEXT NOT NULL, factor_content_id TEXT NOT NULL, source_entity_id TEXT, acquired_world_tick INTEGER NOT NULL, purity_bps INTEGER NOT NULL DEFAULT 10000 CHECK(purity_bps BETWEEN 0 AND 10000), maturity_bps INTEGER NOT NULL DEFAULT 0 CHECK(maturity_bps BETWEEN 0 AND 10000), completeness_bps INTEGER NOT NULL DEFAULT 10000 CHECK(completeness_bps BETWEEN 0 AND 10000), expression_weight_bps INTEGER NOT NULL DEFAULT 0 CHECK(expression_weight_bps BETWEEN 0 AND 10000), state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(factor_instance_id) REFERENCES entities(id), FOREIGN KEY(owner_entity_id) REFERENCES entities(id), FOREIGN KEY(source_entity_id) REFERENCES entities(id) ); CREATE INDEX IF NOT EXISTS idx_factor_instances_owner ON factor_instances(owner_entity_id, factor_content_id); CREATE TABLE IF NOT EXISTS factor_lineage ( child_factor_instance_id TEXT NOT NULL, parent_factor_instance_id TEXT NOT NULL, relation_kind TEXT NOT NULL, ordinal INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(child_factor_instance_id, parent_factor_instance_id), FOREIGN KEY(child_factor_instance_id) REFERENCES factor_instances(factor_instance_id) ON DELETE CASCADE, FOREIGN KEY(parent_factor_instance_id) REFERENCES factor_instances(factor_instance_id) ); CREATE TABLE IF NOT EXISTS entity_classes ( owner_entity_id TEXT NOT NULL, class_content_id TEXT NOT NULL, attained_tier TEXT NOT NULL, current_expression_state TEXT NOT NULL DEFAULT 'expressible', recognized_world_tick INTEGER NOT NULL, updated_world_tick INTEGER NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(owner_entity_id, class_content_id), FOREIGN KEY(owner_entity_id) REFERENCES entities(id) ); CREATE INDEX IF NOT EXISTS idx_entity_classes_class ON entity_classes(class_content_id, attained_tier); CREATE TABLE IF NOT EXISTS grand_class_seats ( class_content_id TEXT PRIMARY KEY, bearer_entity_id TEXT NOT NULL, appointed_world_tick INTEGER NOT NULL, seat_state TEXT NOT NULL DEFAULT 'active', mandate_state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(bearer_entity_id) REFERENCES entities(id) ); CREATE INDEX IF NOT EXISTS idx_grand_class_seats_bearer ON grand_class_seats(bearer_entity_id, seat_state); CREATE TABLE IF NOT EXISTS entity_skills ( owner_entity_id TEXT NOT NULL, skill_content_id TEXT NOT NULL, learned_world_tick INTEGER NOT NULL, current_state TEXT NOT NULL DEFAULT 'learned', development_state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(owner_entity_id, skill_content_id), FOREIGN KEY(owner_entity_id) REFERENCES entities(id) ); CREATE TABLE IF NOT EXISTS skill_provenance ( owner_entity_id TEXT NOT NULL, skill_content_id TEXT NOT NULL, source_kind TEXT NOT NULL, source_content_or_entity_id TEXT NOT NULL, source_world_tick INTEGER NOT NULL, PRIMARY KEY( owner_entity_id, skill_content_id, source_kind, source_content_or_entity_id), FOREIGN KEY(owner_entity_id, skill_content_id) REFERENCES entity_skills(owner_entity_id, skill_content_id) ON DELETE CASCADE ); CREATE TABLE IF NOT EXISTS manifestation_route_nodes ( manifestation_entity_id TEXT NOT NULL, route_content_id TEXT NOT NULL, node_content_id TEXT NOT NULL, state TEXT NOT NULL, entered_world_tick INTEGER, completed_world_tick INTEGER, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(manifestation_entity_id, route_content_id, node_content_id), FOREIGN KEY(manifestation_entity_id) REFERENCES character_manifestations(manifestation_entity_id) ON DELETE CASCADE ); CREATE INDEX IF NOT EXISTS idx_manifestation_route_nodes_state ON manifestation_route_nodes(manifestation_entity_id, state); CREATE TABLE IF NOT EXISTS manifestation_forms ( manifestation_entity_id TEXT NOT NULL, form_content_id TEXT NOT NULL, state TEXT NOT NULL, unlocked_world_tick INTEGER NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(manifestation_entity_id, form_content_id), FOREIGN KEY(manifestation_entity_id) REFERENCES character_manifestations(manifestation_entity_id) ON DELETE CASCADE ); CREATE TABLE IF NOT EXISTS manifestation_reinforcement ( manifestation_entity_id TEXT PRIMARY KEY, reinforcement_state TEXT NOT NULL, max_reinforced INTEGER NOT NULL DEFAULT 0 CHECK(max_reinforced IN (0,1)), updated_world_tick INTEGER NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(manifestation_entity_id) REFERENCES character_manifestations(manifestation_entity_id) ON DELETE CASCADE ); CREATE TABLE IF NOT EXISTS entity_transcendence_state ( entity_id TEXT PRIMARY KEY, grade_content_id TEXT NOT NULL, breakthrough_world_tick INTEGER NOT NULL, qualification_snapshot_json TEXT NOT NULL DEFAULT '{}', proof_provenance_json TEXT NOT NULL DEFAULT '{}', state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(entity_id) REFERENCES entities(id) ); CREATE TABLE IF NOT EXISTS manifestation_world_fantasm_state ( manifestation_entity_id TEXT PRIMARY KEY, grade_content_id TEXT NOT NULL, unlocked_world_tick INTEGER NOT NULL, expression_profile_content_id TEXT, evolution_state_json TEXT NOT NULL DEFAULT '{}', updated_world_tick INTEGER NOT NULL, FOREIGN KEY(manifestation_entity_id) REFERENCES character_manifestations(manifestation_entity_id) ON DELETE CASCADE ); CREATE TABLE IF NOT EXISTS protagonist_world_manifestation_state ( owner_entity_id TEXT PRIMARY KEY, unlocked_world_tick INTEGER NOT NULL, expression_profile_content_id TEXT, provenance_state_json TEXT NOT NULL DEFAULT '{}', evolution_state_json TEXT NOT NULL DEFAULT '{}', updated_world_tick INTEGER NOT NULL, FOREIGN KEY(owner_entity_id) REFERENCES entities(id) ); CREATE TABLE IF NOT EXISTS character_convergences ( convergence_entity_id TEXT PRIMARY KEY, identity_content_id TEXT NOT NULL, result_manifestation_entity_id TEXT NOT NULL, rule_content_id TEXT NOT NULL, world_tick INTEGER NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(convergence_entity_id) REFERENCES entities(id), FOREIGN KEY(result_manifestation_entity_id) REFERENCES character_manifestations(manifestation_entity_id) ); CREATE INDEX IF NOT EXISTS idx_character_convergences_identity ON character_convergences(identity_content_id, world_tick); CREATE TABLE IF NOT EXISTS character_convergence_sources ( convergence_entity_id TEXT NOT NULL, source_manifestation_entity_id TEXT NOT NULL, lineage_content_id TEXT, ordinal INTEGER NOT NULL, PRIMARY KEY(convergence_entity_id, source_manifestation_entity_id), FOREIGN KEY(convergence_entity_id) REFERENCES character_convergences(convergence_entity_id) ON DELETE CASCADE, FOREIGN KEY(source_manifestation_entity_id) REFERENCES character_manifestations(manifestation_entity_id) );");

static const TCHAR* Migration0011Sql =
    TEXT("CREATE TABLE IF NOT EXISTS time_domains ( time_domain_entity_id TEXT PRIMARY KEY, parent_time_domain_entity_id TEXT, rate_numerator INTEGER NOT NULL DEFAULT 1 CHECK(rate_numerator > 0), rate_denominator INTEGER NOT NULL DEFAULT 1 CHECK(rate_denominator > 0), parent_epoch_tick INTEGER NOT NULL DEFAULT 0, local_epoch_tick INTEGER NOT NULL DEFAULT 0, calendar_content_id TEXT, state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(time_domain_entity_id) REFERENCES entities(id), FOREIGN KEY(parent_time_domain_entity_id) REFERENCES time_domains(time_domain_entity_id) ); CREATE INDEX IF NOT EXISTS idx_time_domains_parent ON time_domains(parent_time_domain_entity_id); CREATE TABLE IF NOT EXISTS reality_nodes ( reality_entity_id TEXT PRIMARY KEY, parent_reality_entity_id TEXT, kind TEXT NOT NULL, world_rank_content_id TEXT, time_domain_entity_id TEXT, law_profile_content_id TEXT, state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(reality_entity_id) REFERENCES entities(id), FOREIGN KEY(parent_reality_entity_id) REFERENCES reality_nodes(reality_entity_id), FOREIGN KEY(time_domain_entity_id) REFERENCES time_domains(time_domain_entity_id) ); CREATE INDEX IF NOT EXISTS idx_reality_nodes_parent ON reality_nodes(parent_reality_entity_id); CREATE INDEX IF NOT EXISTS idx_reality_nodes_time ON reality_nodes(time_domain_entity_id); CREATE TABLE IF NOT EXISTS junctions ( junction_entity_id TEXT PRIMARY KEY, from_reality_entity_id TEXT NOT NULL, to_reality_entity_id TEXT NOT NULL, state TEXT NOT NULL, stability_bps INTEGER NOT NULL DEFAULT 10000 CHECK(stability_bps BETWEEN 0 AND 10000), opened_world_tick INTEGER, closed_world_tick INTEGER, requirements_json TEXT NOT NULL DEFAULT '{}', CHECK(from_reality_entity_id <> to_reality_entity_id), FOREIGN KEY(junction_entity_id) REFERENCES entities(id), FOREIGN KEY(from_reality_entity_id) REFERENCES reality_nodes(reality_entity_id), FOREIGN KEY(to_reality_entity_id) REFERENCES reality_nodes(reality_entity_id) ); CREATE INDEX IF NOT EXISTS idx_junctions_from ON junctions(from_reality_entity_id, state); CREATE INDEX IF NOT EXISTS idx_junctions_to ON junctions(to_reality_entity_id, state); CREATE TABLE IF NOT EXISTS world_director_schedule ( schedule_entity_id TEXT PRIMARY KEY, content_id TEXT NOT NULL, template_content_id TEXT, status TEXT NOT NULL, eligible_since_world_tick INTEGER, scheduled_start_world_tick INTEGER, latest_start_world_tick INTEGER, resolution_seed INTEGER NOT NULL, decision_provenance_json TEXT NOT NULL DEFAULT '{}', CHECK( scheduled_start_world_tick IS NULL OR latest_start_world_tick IS NULL OR scheduled_start_world_tick <= latest_start_world_tick), FOREIGN KEY(schedule_entity_id) REFERENCES entities(id) ); CREATE INDEX IF NOT EXISTS idx_world_director_schedule_status ON world_director_schedule(status, scheduled_start_world_tick); CREATE INDEX IF NOT EXISTS idx_world_director_schedule_content ON world_director_schedule(content_id, scheduled_start_world_tick); CREATE TABLE IF NOT EXISTS content_unlock_state ( content_id TEXT PRIMARY KEY, state TEXT NOT NULL, eligible_world_tick INTEGER, released_world_tick INTEGER, state_json TEXT NOT NULL DEFAULT '{}' ); CREATE TABLE IF NOT EXISTS offline_simulation_state ( scope_entity_id TEXT PRIMARY KEY, last_active_world_tick INTEGER NOT NULL, last_catchup_world_tick INTEGER NOT NULL, governor_state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(scope_entity_id) REFERENCES entities(id) );");

static const TCHAR* Migration0012Sql =
    TEXT("ALTER TABLE dispatches ADD COLUMN risk_tolerance_bps INTEGER NOT NULL DEFAULT 5000 CHECK(risk_tolerance_bps BETWEEN 0 AND 10000); ALTER TABLE dispatches ADD COLUMN abort_policy_json TEXT NOT NULL DEFAULT '{}'; ALTER TABLE dispatches ADD COLUMN outcome_state TEXT NOT NULL DEFAULT ''; ALTER TABLE dispatches ADD COLUMN delay_until_world_tick INTEGER; CREATE TABLE IF NOT EXISTS dispatch_objectives ( dispatch_entity_id TEXT NOT NULL, objective_content_id TEXT NOT NULL, priority INTEGER NOT NULL DEFAULT 0, mandatory INTEGER NOT NULL DEFAULT 0 CHECK(mandatory IN (0,1)), target_entity_id TEXT, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(dispatch_entity_id, objective_content_id), FOREIGN KEY(dispatch_entity_id) REFERENCES dispatches(dispatch_entity_id) ON DELETE CASCADE, FOREIGN KEY(target_entity_id) REFERENCES entities(id) ); CREATE INDEX IF NOT EXISTS idx_dispatch_objectives_priority ON dispatch_objectives(dispatch_entity_id, mandatory DESC, priority DESC); CREATE TABLE IF NOT EXISTS dispatch_constraints ( dispatch_entity_id TEXT NOT NULL, constraint_content_id TEXT NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(dispatch_entity_id, constraint_content_id), FOREIGN KEY(dispatch_entity_id) REFERENCES dispatches(dispatch_entity_id) ON DELETE CASCADE ); CREATE TABLE IF NOT EXISTS war_fronts ( front_entity_id TEXT PRIMARY KEY, war_entity_id TEXT NOT NULL, location_entity_id TEXT, reality_entity_id TEXT, state TEXT NOT NULL, start_world_tick INTEGER NOT NULL, end_world_tick INTEGER, state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(front_entity_id) REFERENCES entities(id), FOREIGN KEY(war_entity_id) REFERENCES wars(war_entity_id) ON DELETE CASCADE, FOREIGN KEY(location_entity_id) REFERENCES locations(location_entity_id), FOREIGN KEY(reality_entity_id) REFERENCES reality_nodes(reality_entity_id) ); CREATE INDEX IF NOT EXISTS idx_war_fronts_parent ON war_fronts(war_entity_id, state, start_world_tick); CREATE TABLE IF NOT EXISTS war_objectives ( war_entity_id TEXT NOT NULL, front_entity_id TEXT NOT NULL DEFAULT '', objective_content_id TEXT NOT NULL, target_entity_id TEXT, priority INTEGER NOT NULL DEFAULT 0, status TEXT NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(war_entity_id, front_entity_id, objective_content_id), FOREIGN KEY(war_entity_id) REFERENCES wars(war_entity_id) ON DELETE CASCADE, FOREIGN KEY(target_entity_id) REFERENCES entities(id) ); CREATE INDEX IF NOT EXISTS idx_war_objectives_status ON war_objectives(war_entity_id, status, priority DESC); CREATE TABLE IF NOT EXISTS war_orders ( order_entity_id TEXT PRIMARY KEY, war_entity_id TEXT NOT NULL, front_entity_id TEXT, issuer_entity_id TEXT NOT NULL, recipient_entity_id TEXT NOT NULL, intent_content_id TEXT NOT NULL, constraints_json TEXT NOT NULL DEFAULT '{}', issued_world_tick INTEGER NOT NULL, outcome_state TEXT NOT NULL DEFAULT 'pending', outcome_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(order_entity_id) REFERENCES entities(id), FOREIGN KEY(war_entity_id) REFERENCES wars(war_entity_id) ON DELETE CASCADE, FOREIGN KEY(front_entity_id) REFERENCES war_fronts(front_entity_id), FOREIGN KEY(issuer_entity_id) REFERENCES entities(id), FOREIGN KEY(recipient_entity_id) REFERENCES entities(id) ); CREATE INDEX IF NOT EXISTS idx_war_orders_parent ON war_orders(war_entity_id, issued_world_tick); CREATE TABLE IF NOT EXISTS war_participant_history ( war_entity_id TEXT NOT NULL, faction_entity_id TEXT NOT NULL, side_index INTEGER NOT NULL, joined_world_tick INTEGER NOT NULL, left_world_tick INTEGER, reason TEXT, PRIMARY KEY(war_entity_id, faction_entity_id, joined_world_tick), FOREIGN KEY(war_entity_id) REFERENCES wars(war_entity_id) ON DELETE CASCADE, FOREIGN KEY(faction_entity_id) REFERENCES factions(faction_entity_id) ); CREATE INDEX IF NOT EXISTS idx_war_participant_history_faction ON war_participant_history(faction_entity_id, joined_world_tick); CREATE TABLE IF NOT EXISTS army_capabilities ( army_entity_id TEXT NOT NULL, capability_content_id TEXT NOT NULL, magnitude_sig INTEGER NOT NULL, magnitude_exp INTEGER NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(army_entity_id, capability_content_id), FOREIGN KEY(army_entity_id) REFERENCES armies(army_entity_id) ON DELETE CASCADE ); CREATE TABLE IF NOT EXISTS project_phases ( project_entity_id TEXT NOT NULL, phase_content_id TEXT NOT NULL, sequence INTEGER NOT NULL, status TEXT NOT NULL, start_world_tick INTEGER NOT NULL, resolve_world_tick INTEGER NOT NULL, progress_bps INTEGER NOT NULL DEFAULT 0 CHECK(progress_bps BETWEEN 0 AND 10000), payload_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(project_entity_id, phase_content_id), FOREIGN KEY(project_entity_id) REFERENCES projects(project_entity_id) ON DELETE CASCADE ); CREATE INDEX IF NOT EXISTS idx_project_phases_sequence ON project_phases(project_entity_id, sequence); CREATE TABLE IF NOT EXISTS project_assignments ( project_entity_id TEXT NOT NULL, assignee_entity_id TEXT NOT NULL, role_content_id TEXT NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(project_entity_id, assignee_entity_id, role_content_id), FOREIGN KEY(project_entity_id) REFERENCES projects(project_entity_id) ON DELETE CASCADE, FOREIGN KEY(assignee_entity_id) REFERENCES entities(id) ); CREATE TABLE IF NOT EXISTS civilization_state ( civilization_entity_id TEXT PRIMARY KEY, genre_profile_content_id TEXT NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(civilization_entity_id) REFERENCES entities(id) ); CREATE TABLE IF NOT EXISTS civilization_dimensions ( civilization_entity_id TEXT NOT NULL, dimension_content_id TEXT NOT NULL, grade TEXT NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(civilization_entity_id, dimension_content_id), FOREIGN KEY(civilization_entity_id) REFERENCES civilization_state(civilization_entity_id) ON DELETE CASCADE ); CREATE TABLE IF NOT EXISTS logistics_routes ( route_entity_id TEXT PRIMARY KEY, owner_entity_id TEXT NOT NULL, origin_location_entity_id TEXT, origin_reality_entity_id TEXT, destination_location_entity_id TEXT, destination_reality_entity_id TEXT, transport_capability_content_id TEXT NOT NULL, capacity_sig INTEGER NOT NULL, capacity_exp INTEGER NOT NULL, risk_bps INTEGER NOT NULL DEFAULT 0 CHECK(risk_bps BETWEEN 0 AND 10000), status TEXT NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', CHECK(origin_location_entity_id IS NOT NULL OR origin_reality_entity_id IS NOT NULL), CHECK(destination_location_entity_id IS NOT NULL OR destination_reality_entity_id IS NOT NULL), FOREIGN KEY(route_entity_id) REFERENCES entities(id), FOREIGN KEY(owner_entity_id) REFERENCES entities(id), FOREIGN KEY(origin_location_entity_id) REFERENCES locations(location_entity_id), FOREIGN KEY(origin_reality_entity_id) REFERENCES reality_nodes(reality_entity_id), FOREIGN KEY(destination_location_entity_id) REFERENCES locations(location_entity_id), FOREIGN KEY(destination_reality_entity_id) REFERENCES reality_nodes(reality_entity_id) ); CREATE INDEX IF NOT EXISTS idx_logistics_routes_owner ON logistics_routes(owner_entity_id, status);");

static const TCHAR* Migration0013Sql =
    TEXT("CREATE TABLE IF NOT EXISTS item_instances ( item_entity_id TEXT PRIMARY KEY, definition_content_id TEXT NOT NULL, owner_entity_id TEXT, current_rank_content_id TEXT, quality_content_id TEXT, durability_state_json TEXT NOT NULL DEFAULT '{}', evolution_state_json TEXT NOT NULL DEFAULT '{}', history_state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(item_entity_id) REFERENCES entities(id), FOREIGN KEY(owner_entity_id) REFERENCES entities(id) ); CREATE INDEX IF NOT EXISTS idx_item_instances_owner ON item_instances(owner_entity_id); CREATE TABLE IF NOT EXISTS item_modifiers ( item_entity_id TEXT NOT NULL, modifier_content_id TEXT NOT NULL, ordinal INTEGER NOT NULL DEFAULT 0 CHECK(ordinal >= 0), state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(item_entity_id, modifier_content_id, ordinal), FOREIGN KEY(item_entity_id) REFERENCES item_instances(item_entity_id) ON DELETE CASCADE ); CREATE TABLE IF NOT EXISTS equipment_bindings ( wearer_entity_id TEXT NOT NULL, slot_content_id TEXT NOT NULL, item_entity_id TEXT NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(wearer_entity_id, slot_content_id), FOREIGN KEY(wearer_entity_id) REFERENCES entities(id), FOREIGN KEY(item_entity_id) REFERENCES item_instances(item_entity_id) ); CREATE INDEX IF NOT EXISTS idx_equipment_bindings_item ON equipment_bindings(item_entity_id); CREATE TABLE IF NOT EXISTS inventory_containers ( container_entity_id TEXT PRIMARY KEY, owner_entity_id TEXT NOT NULL, container_type_content_id TEXT NOT NULL, capacity_state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(container_entity_id) REFERENCES entities(id), FOREIGN KEY(owner_entity_id) REFERENCES entities(id) ); CREATE INDEX IF NOT EXISTS idx_inventory_containers_owner ON inventory_containers(owner_entity_id); CREATE TABLE IF NOT EXISTS container_contents ( container_entity_id TEXT NOT NULL, item_entity_id TEXT NOT NULL, amount INTEGER NOT NULL DEFAULT 1 CHECK(amount > 0), PRIMARY KEY(container_entity_id, item_entity_id), FOREIGN KEY(container_entity_id) REFERENCES inventory_containers(container_entity_id) ON DELETE CASCADE, FOREIGN KEY(item_entity_id) REFERENCES item_instances(item_entity_id) ); CREATE TABLE IF NOT EXISTS item_owner_affinity ( item_entity_id TEXT NOT NULL, owner_entity_id TEXT NOT NULL, affinity_value INTEGER NOT NULL DEFAULT 0, milestone_content_id TEXT, updated_world_tick INTEGER NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(item_entity_id, owner_entity_id), FOREIGN KEY(item_entity_id) REFERENCES item_instances(item_entity_id) ON DELETE CASCADE, FOREIGN KEY(owner_entity_id) REFERENCES entities(id) ); CREATE TABLE IF NOT EXISTS entity_equipment_proficiency ( owner_entity_id TEXT NOT NULL, proficiency_content_id TEXT NOT NULL, proficiency_value INTEGER NOT NULL DEFAULT 0, grade_content_id TEXT, updated_world_tick INTEGER NOT NULL, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(owner_entity_id, proficiency_content_id), FOREIGN KEY(owner_entity_id) REFERENCES entities(id) ); CREATE TABLE IF NOT EXISTS manifestation_presentation_state ( manifestation_entity_id TEXT PRIMARY KEY, selected_skin_content_id TEXT, outfit_state_json TEXT NOT NULL DEFAULT '{}', presentation_variant_state_json TEXT NOT NULL DEFAULT '{}', updated_world_tick INTEGER NOT NULL, FOREIGN KEY(manifestation_entity_id) REFERENCES character_manifestations(manifestation_entity_id) ON DELETE CASCADE ); CREATE TABLE IF NOT EXISTS owned_presentation_unlocks ( owner_entity_id TEXT NOT NULL, presentation_content_id TEXT NOT NULL, acquired_world_tick INTEGER NOT NULL, state TEXT NOT NULL DEFAULT 'owned', PRIMARY KEY(owner_entity_id, presentation_content_id), FOREIGN KEY(owner_entity_id) REFERENCES entities(id) ); ALTER TABLE knowledge_facts ADD COLUMN belief_state TEXT NOT NULL DEFAULT 'believed'; ALTER TABLE knowledge_facts ADD COLUMN confidence_bps INTEGER NOT NULL DEFAULT 10000 CHECK(confidence_bps BETWEEN 0 AND 10000); ALTER TABLE knowledge_facts ADD COLUMN source_entity_id TEXT; ALTER TABLE knowledge_facts ADD COLUMN source_event_id TEXT; ALTER TABLE knowledge_facts ADD COLUMN evidence_world_tick INTEGER; ALTER TABLE knowledge_facts ADD COLUMN language_context_content_id TEXT; CREATE TABLE IF NOT EXISTS entity_languages ( entity_id TEXT NOT NULL, language_content_id TEXT NOT NULL, spoken_proficiency_bps INTEGER NOT NULL DEFAULT 0 CHECK(spoken_proficiency_bps BETWEEN 0 AND 10000), written_proficiency_bps INTEGER NOT NULL DEFAULT 0 CHECK(written_proficiency_bps BETWEEN 0 AND 10000), state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(entity_id, language_content_id), FOREIGN KEY(entity_id) REFERENCES entities(id) ); CREATE TABLE IF NOT EXISTS semantic_memories ( memory_entity_id TEXT PRIMARY KEY, owner_entity_id TEXT NOT NULL, subject_entity_id TEXT, source_event_id TEXT, memory_type_content_id TEXT NOT NULL, salience_bps INTEGER NOT NULL DEFAULT 0 CHECK(salience_bps BETWEEN 0 AND 10000), state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(memory_entity_id) REFERENCES entities(id), FOREIGN KEY(owner_entity_id) REFERENCES entities(id), FOREIGN KEY(subject_entity_id) REFERENCES entities(id), FOREIGN KEY(source_event_id) REFERENCES world_events(event_id) ); CREATE INDEX IF NOT EXISTS idx_semantic_memories_owner ON semantic_memories(owner_entity_id, salience_bps DESC); CREATE TABLE IF NOT EXISTS npc_promotion_state ( entity_id TEXT PRIMARY KEY, simulation_tier_content_id TEXT NOT NULL, promoted_world_tick INTEGER NOT NULL, reason_event_id TEXT, presentation_package_state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(entity_id) REFERENCES entities(id), FOREIGN KEY(reason_event_id) REFERENCES world_events(event_id) ); CREATE TABLE IF NOT EXISTS character_adult_runtime_state ( character_entity_id TEXT PRIMARY KEY, current_profile_variant_content_id TEXT, mutable_context_state_json TEXT NOT NULL DEFAULT '{}', updated_world_tick INTEGER NOT NULL, FOREIGN KEY(character_entity_id) REFERENCES entities(id) ); CREATE TABLE IF NOT EXISTS heroic_records ( record_entity_id TEXT PRIMARY KEY, source_world_entity_id TEXT NOT NULL, identity_content_id TEXT NOT NULL, death_event_id TEXT NOT NULL, created_world_tick INTEGER NOT NULL, pattern_content_id TEXT, gacha_access_state TEXT NOT NULL DEFAULT 'locked', state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(record_entity_id) REFERENCES entities(id), FOREIGN KEY(source_world_entity_id) REFERENCES entities(id), FOREIGN KEY(death_event_id) REFERENCES world_events(event_id) ); CREATE INDEX IF NOT EXISTS idx_heroic_records_identity ON heroic_records(identity_content_id, created_world_tick);");

static const TCHAR* Migration0014Sql =
    TEXT("ALTER TABLE content_packages ADD COLUMN category TEXT NOT NULL DEFAULT 'generic'; ALTER TABLE content_packages ADD COLUMN install_uri TEXT NOT NULL DEFAULT ''; ALTER TABLE content_packages ADD COLUMN storage_class TEXT NOT NULL DEFAULT 'local_hot'; ALTER TABLE content_packages ADD COLUMN sealed_state TEXT NOT NULL DEFAULT 'visible'; ALTER TABLE content_packages ADD COLUMN download_state TEXT NOT NULL DEFAULT 'installed'; ALTER TABLE content_packages ADD COLUMN compatibility_json TEXT NOT NULL DEFAULT '{}'; CREATE TABLE IF NOT EXISTS package_dependencies ( package_id TEXT NOT NULL, dependency_package_id TEXT NOT NULL, minimum_version INTEGER NOT NULL CHECK(minimum_version > 0), PRIMARY KEY(package_id, dependency_package_id), CHECK(package_id <> dependency_package_id), FOREIGN KEY(package_id) REFERENCES content_packages(package_id) ON DELETE CASCADE, FOREIGN KEY(dependency_package_id) REFERENCES content_packages(package_id) ); CREATE TABLE IF NOT EXISTS reports ( report_entity_id TEXT PRIMARY KEY, owner_entity_id TEXT NOT NULL, source_world_event_id TEXT, category TEXT NOT NULL, priority INTEGER NOT NULL DEFAULT 0, created_world_tick INTEGER NOT NULL, acknowledged_world_tick INTEGER, payload_json TEXT NOT NULL DEFAULT '{}', CHECK(acknowledged_world_tick IS NULL OR acknowledged_world_tick >= created_world_tick), FOREIGN KEY(report_entity_id) REFERENCES entities(id), FOREIGN KEY(owner_entity_id) REFERENCES entities(id), FOREIGN KEY(source_world_event_id) REFERENCES world_events(event_id) ); CREATE INDEX IF NOT EXISTS idx_reports_owner ON reports(owner_entity_id, acknowledged_world_tick, priority DESC, created_world_tick DESC); CREATE TABLE IF NOT EXISTS report_delivery ( report_entity_id TEXT NOT NULL, channel TEXT NOT NULL, state TEXT NOT NULL, scheduled_real_utc TEXT, delivered_real_utc TEXT, platform_notification_id TEXT, privacy_state TEXT NOT NULL DEFAULT 'default', PRIMARY KEY(report_entity_id, channel), FOREIGN KEY(report_entity_id) REFERENCES reports(report_entity_id) ON DELETE CASCADE ); CREATE TABLE IF NOT EXISTS manifestation_management_metadata ( manifestation_entity_id TEXT PRIMARY KEY, favorite INTEGER NOT NULL DEFAULT 0 CHECK(favorite IN (0,1)), protected_state INTEGER NOT NULL DEFAULT 0 CHECK(protected_state IN (0,1)), locked_state INTEGER NOT NULL DEFAULT 0 CHECK(locked_state IN (0,1)), updated_world_tick INTEGER NOT NULL DEFAULT 0, state_json TEXT NOT NULL DEFAULT '{}', FOREIGN KEY(manifestation_entity_id) REFERENCES character_manifestations(manifestation_entity_id) ON DELETE CASCADE ); CREATE TABLE IF NOT EXISTS manifestation_context_selection ( owner_entity_id TEXT NOT NULL, context_content_id TEXT NOT NULL, manifestation_entity_id TEXT NOT NULL, updated_world_tick INTEGER NOT NULL DEFAULT 0, state_json TEXT NOT NULL DEFAULT '{}', PRIMARY KEY(owner_entity_id, context_content_id), FOREIGN KEY(owner_entity_id) REFERENCES entities(id), FOREIGN KEY(manifestation_entity_id) REFERENCES character_manifestations(manifestation_entity_id) ); CREATE INDEX IF NOT EXISTS idx_manifestation_context_selection_manifestation ON manifestation_context_selection(manifestation_entity_id);");

static const TCHAR* Migration0015Sql =
    TEXT("ALTER TABLE domain_cores ADD COLUMN durability_exact TEXT NOT NULL DEFAULT ''; ")
    TEXT("ALTER TABLE domain_cores ADD COLUMN max_durability_exact TEXT NOT NULL DEFAULT '';");

static const TCHAR* Migration0016Sql =
    TEXT("CREATE INDEX IF NOT EXISTS idx_world_events_gacha_unlock_receipt ")
    TEXT("ON world_events(primary_entity_id, world_tick) ")
    TEXT("WHERE lower(event_type) = 'gacha.permanently_unlocked'; ")
    TEXT("WITH first_unlock AS ( ")
    TEXT("SELECT primary_entity_id AS ruler_id, MIN(world_tick) AS unlock_tick ")
    TEXT("FROM world_events ")
    TEXT("WHERE lower(event_type) = 'gacha.permanently_unlocked' ")
    TEXT("AND primary_entity_id IS NOT NULL AND typeof(world_tick) = 'integer' AND world_tick >= 0 ")
    TEXT("GROUP BY primary_entity_id ")
    TEXT(") ")
    TEXT("INSERT INTO ruler_gacha_access(ruler_entity_id, unlocked_world_tick, permanently_unlocked, updated_world_tick) ")
    TEXT("SELECT ruler_id, unlock_tick, 1, unlock_tick FROM first_unlock WHERE unlock_tick IS NOT NULL ")
    TEXT("ON CONFLICT(ruler_entity_id) DO UPDATE SET ")
    TEXT("qualification_start_world_tick = CASE ")
    TEXT("WHEN ruler_gacha_access.qualification_start_world_tick BETWEEN 0 AND excluded.unlocked_world_tick ")
    TEXT("THEN ruler_gacha_access.qualification_start_world_tick ELSE NULL END, ")
    TEXT("qualification_suspended_world_tick = CASE ")
    TEXT("WHEN ruler_gacha_access.qualification_start_world_tick >= 0 ")
    TEXT("AND ruler_gacha_access.qualification_suspended_world_tick ")
    TEXT("BETWEEN ruler_gacha_access.qualification_start_world_tick AND excluded.unlocked_world_tick ")
    TEXT("THEN ruler_gacha_access.qualification_suspended_world_tick ELSE NULL END, ")
    TEXT("unlocked_world_tick = excluded.unlocked_world_tick, ")
    TEXT("permanently_unlocked = 1, ")
    TEXT("updated_world_tick = max(ruler_gacha_access.updated_world_tick, excluded.updated_world_tick); ")
    TEXT("UPDATE ruler_sovereignty_state SET historical_peak_title = lower(current_title) ")
    TEXT("WHERE (lower(current_title) = 'overlord' AND lower(historical_peak_title) <> 'overlord') ")
    TEXT("OR (lower(current_title) = 'ruler' AND lower(historical_peak_title) = 'none'); ")
    TEXT("CREATE TRIGGER IF NOT EXISTS retain_gacha_unlock_history ")
    TEXT("BEFORE UPDATE OF permanently_unlocked, unlocked_world_tick ON ruler_gacha_access ")
    TEXT("WHEN OLD.permanently_unlocked = 1 AND ( ")
    TEXT("NEW.permanently_unlocked IS NOT 1 OR NEW.unlocked_world_tick IS NOT OLD.unlocked_world_tick) ")
    TEXT("BEGIN ")
    TEXT("SELECT RAISE(ABORT, 'Permanent gacha access and its original unlock tick are immutable'); ")
    TEXT("END; ")
    TEXT("CREATE TRIGGER IF NOT EXISTS retain_sovereignty_peak ")
    TEXT("BEFORE UPDATE OF historical_peak_title ON ruler_sovereignty_state ")
    TEXT("WHEN (lower(OLD.historical_peak_title) = 'overlord' AND lower(NEW.historical_peak_title) <> 'overlord') ")
    TEXT("OR (lower(OLD.historical_peak_title) = 'ruler' AND lower(NEW.historical_peak_title) NOT IN ('ruler', 'overlord')) ")
    TEXT("BEGIN ")
    TEXT("SELECT RAISE(ABORT, 'Historical sovereignty peak cannot decrease'); ")
    TEXT("END; ")
    TEXT("CREATE TRIGGER IF NOT EXISTS retain_war_front_origin ")
    TEXT("BEFORE UPDATE OF war_entity_id, start_world_tick ON war_fronts ")
    TEXT("WHEN NEW.war_entity_id IS NOT OLD.war_entity_id OR NEW.start_world_tick IS NOT OLD.start_world_tick ")
    TEXT("BEGIN ")
    TEXT("SELECT RAISE(ABORT, 'War front parent and start tick are immutable'); ")
    TEXT("END; ")
    TEXT("CREATE TRIGGER IF NOT EXISTS validate_war_objective_front_insert ")
    TEXT("BEFORE INSERT ON war_objectives ")
    TEXT("WHEN NEW.front_entity_id <> '' AND NOT EXISTS ( ")
    TEXT("SELECT 1 FROM war_fronts WHERE front_entity_id = NEW.front_entity_id AND war_entity_id = NEW.war_entity_id) ")
    TEXT("BEGIN ")
    TEXT("SELECT RAISE(ABORT, 'War objective front must belong to its War'); ")
    TEXT("END; ")
    TEXT("CREATE TRIGGER IF NOT EXISTS validate_war_objective_front_update ")
    TEXT("BEFORE UPDATE OF front_entity_id, war_entity_id ON war_objectives ")
    TEXT("WHEN NEW.front_entity_id <> '' AND NOT EXISTS ( ")
    TEXT("SELECT 1 FROM war_fronts WHERE front_entity_id = NEW.front_entity_id AND war_entity_id = NEW.war_entity_id) ")
    TEXT("BEGIN ")
    TEXT("SELECT RAISE(ABORT, 'War objective front must belong to its War'); ")
    TEXT("END; ")
    TEXT("CREATE TRIGGER IF NOT EXISTS validate_war_order_front_insert ")
    TEXT("BEFORE INSERT ON war_orders ")
    TEXT("WHEN NEW.front_entity_id IS NOT NULL AND NOT EXISTS ( ")
    TEXT("SELECT 1 FROM war_fronts WHERE front_entity_id = NEW.front_entity_id AND war_entity_id = NEW.war_entity_id) ")
    TEXT("BEGIN ")
    TEXT("SELECT RAISE(ABORT, 'War order front must belong to its War'); ")
    TEXT("END; ")
    TEXT("CREATE TRIGGER IF NOT EXISTS validate_war_order_front_update ")
    TEXT("BEFORE UPDATE OF front_entity_id, war_entity_id ON war_orders ")
    TEXT("WHEN NEW.front_entity_id IS NOT NULL AND NOT EXISTS ( ")
    TEXT("SELECT 1 FROM war_fronts WHERE front_entity_id = NEW.front_entity_id AND war_entity_id = NEW.war_entity_id) ")
    TEXT("BEGIN ")
    TEXT("SELECT RAISE(ABORT, 'War order front must belong to its War'); ")
    TEXT("END; ");

static const TCHAR* Migration0017Sql =
    TEXT("CREATE TABLE m0017_domain_core_lineage AS SELECT * FROM domain_core_lineage; ")
    TEXT("CREATE TABLE m0017_domain_core_fusions AS SELECT * FROM domain_core_fusions; ")
    TEXT("CREATE TABLE m0017_domain_core_concepts AS SELECT * FROM domain_core_concepts; ")
    TEXT("CREATE TABLE m0017_territory_domain_state AS SELECT * FROM territory_domain_state; ")
    TEXT("CREATE TABLE m0017_domain_core_aspects AS SELECT * FROM domain_core_aspects; ")
    TEXT("DROP TABLE domain_core_lineage; ")
    TEXT("DROP TABLE domain_core_fusions; ")
    TEXT("DROP TABLE domain_core_concepts; ")
    TEXT("DROP TABLE territory_domain_state; ")
    TEXT("DROP TABLE domain_core_aspects; ")
    TEXT("CREATE TABLE domain_cores_0017 ( ")
    TEXT("core_entity_id              TEXT PRIMARY KEY, ")
    TEXT("territory_entity_id         TEXT NOT NULL, ")
    TEXT("controller_ruler_entity_id  TEXT, ")
    TEXT("lifecycle                   INTEGER NOT NULL, ")
    TEXT("durability_sig              INTEGER NOT NULL DEFAULT 0, ")
    TEXT("durability_exp              INTEGER NOT NULL DEFAULT 0, ")
    TEXT("max_durability_sig          INTEGER NOT NULL DEFAULT 0, ")
    TEXT("max_durability_exp          INTEGER NOT NULL DEFAULT 0, ")
    TEXT("durability_exact            TEXT NOT NULL DEFAULT '', ")
    TEXT("max_durability_exact        TEXT NOT NULL DEFAULT '', ")
    TEXT("FOREIGN KEY(core_entity_id) REFERENCES entities(id), ")
    TEXT("FOREIGN KEY(territory_entity_id) REFERENCES territories(territory_entity_id), ")
    TEXT("FOREIGN KEY(controller_ruler_entity_id) REFERENCES entities(id) ")
    TEXT("); ")
    TEXT("INSERT INTO domain_cores_0017 SELECT * FROM domain_cores; ")
    TEXT("DROP TABLE domain_cores; ")
    TEXT("ALTER TABLE domain_cores_0017 RENAME TO domain_cores; ")
    TEXT("CREATE UNIQUE INDEX idx_one_live_domain_core_per_territory ")
    TEXT("ON domain_cores(territory_entity_id) WHERE lifecycle IN (0,1); ")
    TEXT("CREATE INDEX idx_domain_core_territory_history ON domain_cores(territory_entity_id); ")
    TEXT("CREATE TABLE IF NOT EXISTS domain_core_aspects ( ")
    TEXT("core_entity_id      TEXT NOT NULL, ")
    TEXT("aspect_content_id   TEXT NOT NULL, ")
    TEXT("grade               INTEGER NOT NULL DEFAULT 0, ")
    TEXT("PRIMARY KEY(core_entity_id, aspect_content_id), ")
    TEXT("FOREIGN KEY(core_entity_id) REFERENCES domain_cores(core_entity_id) ON DELETE CASCADE ")
    TEXT("); ")
    TEXT("CREATE TABLE IF NOT EXISTS territory_domain_state ( ")
    TEXT("territory_entity_id TEXT PRIMARY KEY, ")
    TEXT("active_core_entity_id TEXT, ")
    TEXT("domain_state TEXT NOT NULL DEFAULT 'none', ")
    TEXT("heart_lost_world_tick INTEGER, ")
    TEXT("ruin_started_world_tick INTEGER, ")
    TEXT("reconstitution_project_entity_id TEXT, ")
    TEXT("state_json TEXT NOT NULL DEFAULT '{}', ")
    TEXT("FOREIGN KEY(territory_entity_id) ")
    TEXT("REFERENCES territories(territory_entity_id), ")
    TEXT("FOREIGN KEY(active_core_entity_id) ")
    TEXT("REFERENCES domain_cores(core_entity_id), ")
    TEXT("FOREIGN KEY(reconstitution_project_entity_id) ")
    TEXT("REFERENCES projects(project_entity_id) ")
    TEXT("); ")
    TEXT("CREATE INDEX IF NOT EXISTS idx_territory_domain_active_core ")
    TEXT("ON territory_domain_state(active_core_entity_id); ")
    TEXT("CREATE TABLE IF NOT EXISTS domain_core_concepts ( ")
    TEXT("core_entity_id TEXT NOT NULL, ")
    TEXT("concept_content_id TEXT NOT NULL, ")
    TEXT("grade INTEGER NOT NULL DEFAULT 0, ")
    TEXT("origin_source_core_entity_id TEXT, ")
    TEXT("synthesis_rule_content_id TEXT, ")
    TEXT("state_json TEXT NOT NULL DEFAULT '{}', ")
    TEXT("PRIMARY KEY(core_entity_id, concept_content_id), ")
    TEXT("FOREIGN KEY(core_entity_id) ")
    TEXT("REFERENCES domain_cores(core_entity_id) ON DELETE CASCADE, ")
    TEXT("FOREIGN KEY(origin_source_core_entity_id) ")
    TEXT("REFERENCES domain_cores(core_entity_id) ")
    TEXT("); ")
    TEXT("CREATE INDEX IF NOT EXISTS idx_domain_core_concepts_origin ")
    TEXT("ON domain_core_concepts(origin_source_core_entity_id); ")
    TEXT("CREATE TABLE IF NOT EXISTS domain_core_fusions ( ")
    TEXT("fusion_entity_id TEXT PRIMARY KEY, ")
    TEXT("result_core_entity_id TEXT NOT NULL, ")
    TEXT("absorber_core_entity_id TEXT NOT NULL, ")
    TEXT("absorbed_core_entity_id TEXT NOT NULL, ")
    TEXT("fusion_world_tick INTEGER NOT NULL, ")
    TEXT("sequence_ordinal INTEGER NOT NULL CHECK (sequence_ordinal >= 0), ")
    TEXT("synthesis_rule_content_id TEXT, ")
    TEXT("outcome_kind TEXT NOT NULL, ")
    TEXT("resolution_seed INTEGER NOT NULL DEFAULT 0, ")
    TEXT("instability_state_json TEXT NOT NULL DEFAULT '{}', ")
    TEXT("FOREIGN KEY(fusion_entity_id) REFERENCES entities(id), ")
    TEXT("FOREIGN KEY(result_core_entity_id) REFERENCES domain_cores(core_entity_id), ")
    TEXT("FOREIGN KEY(absorber_core_entity_id) REFERENCES domain_cores(core_entity_id), ")
    TEXT("FOREIGN KEY(absorbed_core_entity_id) REFERENCES domain_cores(core_entity_id), ")
    TEXT("UNIQUE(result_core_entity_id, sequence_ordinal) ")
    TEXT("); ")
    TEXT("CREATE INDEX IF NOT EXISTS idx_domain_core_fusions_absorber ")
    TEXT("ON domain_core_fusions(absorber_core_entity_id, fusion_world_tick); ")
    TEXT("CREATE INDEX IF NOT EXISTS idx_domain_core_fusions_absorbed ")
    TEXT("ON domain_core_fusions(absorbed_core_entity_id, fusion_world_tick); ")
    TEXT("CREATE TABLE IF NOT EXISTS domain_core_lineage ( ")
    TEXT("result_core_entity_id TEXT NOT NULL, ")
    TEXT("source_core_entity_id TEXT NOT NULL, ")
    TEXT("fusion_entity_id TEXT NOT NULL, ")
    TEXT("lineage_role TEXT NOT NULL, ")
    TEXT("PRIMARY KEY( ")
    TEXT("result_core_entity_id, ")
    TEXT("source_core_entity_id, ")
    TEXT("fusion_entity_id), ")
    TEXT("FOREIGN KEY(result_core_entity_id) ")
    TEXT("REFERENCES domain_cores(core_entity_id), ")
    TEXT("FOREIGN KEY(source_core_entity_id) ")
    TEXT("REFERENCES domain_cores(core_entity_id), ")
    TEXT("FOREIGN KEY(fusion_entity_id) ")
    TEXT("REFERENCES domain_core_fusions(fusion_entity_id) ")
    TEXT("ON DELETE CASCADE ")
    TEXT("); ")
    TEXT("CREATE INDEX IF NOT EXISTS idx_domain_core_lineage_source ")
    TEXT("ON domain_core_lineage(source_core_entity_id); ")
    TEXT("INSERT INTO domain_core_aspects SELECT * FROM m0017_domain_core_aspects; ")
    TEXT("INSERT INTO territory_domain_state SELECT * FROM m0017_territory_domain_state; ")
    TEXT("INSERT INTO domain_core_concepts SELECT * FROM m0017_domain_core_concepts; ")
    TEXT("INSERT INTO domain_core_fusions SELECT * FROM m0017_domain_core_fusions; ")
    TEXT("INSERT INTO domain_core_lineage SELECT * FROM m0017_domain_core_lineage; ")
    TEXT("DROP TABLE m0017_domain_core_lineage; ")
    TEXT("DROP TABLE m0017_domain_core_fusions; ")
    TEXT("DROP TABLE m0017_domain_core_concepts; ")
    TEXT("DROP TABLE m0017_territory_domain_state; ")
    TEXT("DROP TABLE m0017_domain_core_aspects; ")
    TEXT("CREATE TRIGGER validate_terminal_domain_core_update ")
    TEXT("BEFORE UPDATE OF territory_entity_id, lifecycle ON domain_cores ")
    TEXT("WHEN OLD.lifecycle IN (2,3) AND ")
    TEXT("(NEW.territory_entity_id IS NOT OLD.territory_entity_id OR NEW.lifecycle IS NOT OLD.lifecycle) ")
    TEXT("AND NOT (OLD.lifecycle = 2 AND NEW.lifecycle = 1 ")
    TEXT("AND NEW.territory_entity_id IS OLD.territory_entity_id ")
    TEXT("AND EXISTS (SELECT 1 FROM territory_domain_state ds ")
    TEXT("JOIN projects p ON p.project_entity_id = ds.reconstitution_project_entity_id ")
    TEXT("WHERE ds.territory_entity_id = OLD.territory_entity_id ")
    TEXT("AND lower(ds.domain_state) = 'reconstituting' AND p.status = 2)) ")
    TEXT("BEGIN SELECT RAISE(ABORT, 'Retained terminal Domain Core history cannot be rewritten'); END; ")
    TEXT("CREATE TRIGGER validate_terminal_domain_core_delete ")
    TEXT("BEFORE DELETE ON domain_cores WHEN OLD.lifecycle IN (2,3) ")
    TEXT("BEGIN SELECT RAISE(ABORT, 'Retained terminal Domain Core history cannot be deleted'); END; ");

static const TCHAR* Migration0018Sql =
    TEXT("CREATE TABLE time_domain_mapping_history ( ")
    TEXT("time_domain_entity_id TEXT NOT NULL REFERENCES time_domains(time_domain_entity_id), ")
    TEXT("effective_world_tick INTEGER NOT NULL CHECK(typeof(effective_world_tick)='integer' AND effective_world_tick>=0), ")
    TEXT("parent_time_domain_entity_id TEXT REFERENCES time_domains(time_domain_entity_id), ")
    TEXT("rate_numerator INTEGER NOT NULL CHECK(typeof(rate_numerator)='integer' AND rate_numerator>0), ")
    TEXT("rate_denominator INTEGER NOT NULL CHECK(typeof(rate_denominator)='integer' AND rate_denominator>0), ")
    TEXT("parent_epoch_tick INTEGER NOT NULL CHECK(typeof(parent_epoch_tick)='integer'), ")
    TEXT("local_epoch_tick INTEGER NOT NULL CHECK(typeof(local_epoch_tick)='integer'), ")
    TEXT("calendar_content_id TEXT, ")
    TEXT("PRIMARY KEY (time_domain_entity_id,effective_world_tick) ")
    TEXT("); ");

static const TCHAR* Migration0019Sql =
    TEXT("ALTER TABLE resource_balances ADD COLUMN updated_world_tick INTEGER ")
    TEXT("CHECK(updated_world_tick IS NULL OR (typeof(updated_world_tick) = 'integer' AND updated_world_tick >= 0));");

static const TCHAR* Migration0020Sql =
    TEXT("ALTER TABLE location_territories ADD COLUMN coverage_observed_world_tick INTEGER ")
    TEXT("CHECK(coverage_observed_world_tick IS NULL OR (typeof(coverage_observed_world_tick)='integer' AND coverage_observed_world_tick>=0)); ")
    TEXT("ALTER TABLE location_territories ADD COLUMN coverage_legacy_precedes_history INTEGER NOT NULL DEFAULT 0 ")
    TEXT("CHECK(coverage_legacy_precedes_history IN (0,1)); ")
    TEXT("ALTER TABLE location_territories ADD COLUMN coverage_origin INTEGER NOT NULL DEFAULT 0 ")
    TEXT("CHECK(coverage_origin IN (0,1,2)); ")
    TEXT("CREATE TABLE location_territory_coverage_history ( ")
    TEXT("location_entity_id TEXT NOT NULL, ")
    TEXT("territory_entity_id TEXT NOT NULL, ")
    TEXT("effective_world_tick INTEGER NOT NULL CHECK(typeof(effective_world_tick)='integer' AND effective_world_tick>=0), ")
    TEXT("relation_kind TEXT NOT NULL, ")
    TEXT("coverage_bps INTEGER NOT NULL CHECK(typeof(coverage_bps)='integer' AND coverage_bps BETWEEN 0 AND 10000), ")
    TEXT("PRIMARY KEY(location_entity_id,territory_entity_id,effective_world_tick), ")
    TEXT("FOREIGN KEY(location_entity_id,territory_entity_id) REFERENCES location_territories(location_entity_id,territory_entity_id) ")
    TEXT("); ")
    TEXT("CREATE TRIGGER record_location_territory_coverage_insert AFTER INSERT ON location_territories ")
    TEXT("WHEN NEW.coverage_observed_world_tick IS NOT NULL ")
    TEXT("BEGIN ")
    TEXT("INSERT INTO location_territory_coverage_history ")
    TEXT("VALUES(NEW.location_entity_id,NEW.territory_entity_id,NEW.coverage_observed_world_tick,NEW.relation_kind,NEW.coverage_bps); ")
    TEXT("END; ")
    TEXT("CREATE TRIGGER record_location_territory_coverage_update AFTER UPDATE ON location_territories ")
    TEXT("WHEN NEW.coverage_observed_world_tick IS NOT NULL AND ( ")
    TEXT("NEW.coverage_observed_world_tick IS NOT OLD.coverage_observed_world_tick OR ")
    TEXT("NEW.relation_kind IS NOT OLD.relation_kind OR NEW.coverage_bps IS NOT OLD.coverage_bps) ")
    TEXT("BEGIN ")
    TEXT("INSERT INTO location_territory_coverage_history ")
    TEXT("VALUES(NEW.location_entity_id,NEW.territory_entity_id,NEW.coverage_observed_world_tick,NEW.relation_kind,NEW.coverage_bps) ")
    TEXT("ON CONFLICT(location_entity_id,territory_entity_id,effective_world_tick) DO UPDATE SET ")
    TEXT("relation_kind=excluded.relation_kind,coverage_bps=excluded.coverage_bps; ")
    TEXT("END; ");

static const TCHAR* Migration0021Sql =
    TEXT("ALTER TABLE entity_skills ADD COLUMN state_observed_world_tick INTEGER ")
    TEXT("CHECK(state_observed_world_tick IS NULL OR (typeof(state_observed_world_tick)='integer' ")
    TEXT("AND state_observed_world_tick >= learned_world_tick AND state_observed_world_tick >= 0)); ");

static const FOGMigrationDefinition Migrations[] =
{
    {1, TEXT("bootstrap"), Migration0001Sql, {}, {}},
    {2, TEXT("character_manifestations"), Migration0002Sql, {}, {}},
    {3, TEXT("world_location_state"), Migration0003Sql, {}, {}},
    {4, TEXT("territory_resources_projects"), Migration0004Sql, {}, {}},
    {5, TEXT("dispatch_faction_war"), Migration0005Sql, {}, {}},
    {6, TEXT("gacha_state"), Migration0006Sql, {}, {}},
    {
        7,
        TEXT("manifestation_instances"),
        Migration0007Sql,
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.MigrateLegacyDuplicateManifestations0007(Error);
        },
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.ValidateManifestationMigration0007(Error);
        }
    },
    {
        8,
        TEXT("territory_sovereignty_gacha_access"),
        Migration0008Sql,
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.MigrateTerritorySovereignty0008(Error);
        },
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.ValidateTerritorySovereigntyMigration0008(Error);
        }
    },
    {
        9,
        TEXT("domain_heart_core_fusion"),
        Migration0009Sql,
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.MigrateDomainHeartAndConcepts0009(Error);
        },
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.ValidateDomainHeartMigration0009(Error);
        }
    },
    {
        10,
        TEXT("normalized_progression"),
        Migration0010Sql,
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.MigrateProgression0010(Error);
        },
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.ValidateProgressionMigration0010(Error);
        }
    },
    {
        11,
        TEXT("reality_time_world_director"),
        Migration0011Sql,
        {},
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.ValidateRealityTimeDirectorMigration0011(Error);
        }
    },
    {
        12,
        TEXT("strategy_civilization_logistics"),
        Migration0012Sql,
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.MigrateStrategy0012(Error);
        },
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.ValidateStrategyMigration0012(Error);
        }
    },
    {
        13,
        TEXT("items_knowledge_character_runtime"),
        Migration0013Sql,
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.MigrateItemsKnowledgeCharacters0013(Error);
        },
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.ValidateItemsKnowledgeCharactersMigration0013(Error);
        }
    },
    {
        14,
        TEXT("packages_reports_management"),
        Migration0014Sql,
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.MigratePackagesReportsManagement0014(Error);
        },
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.ValidatePackagesReportsManagementMigration0014(Error);
        }
    },
    {
        15,
        TEXT("domain_core_exact_durability"),
        Migration0015Sql,
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.MigrateDomainCoreDurability0015(Error);
        },
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.ValidateDomainCoreDurability0015(Error);
        }
    },
    {
        16,
        TEXT("canonical_authority_history"),
        Migration0016Sql,
        {},
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.ValidateCanonicalAuthorityMigration0016(Error);
        }
    },
    {
        17,
        TEXT("domain_core_history"),
        Migration0017Sql,
        {},
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.ValidateDomainCoreHistoryMigration0017(Error);
        }
    },
    {
        18,
        TEXT("time_domain_mapping_history"),
        Migration0018Sql,
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.MigrateTimeDomainMapping0018(Error);
        },
        [](FOGSQLiteWorldStore& Store, FString& Error)
        {
            return Store.ValidateTimeDomainMappingMigration0018(Error);
        }
    },
    {19, TEXT("exact_resource_wallet_timeline"), Migration0019Sql, {},
        [](FOGSQLiteWorldStore& Store, FString& Error) { return Store.ValidateResourceWalletTimeline0019(Error); }},
    {20, TEXT("location_territory_coverage_history"), Migration0020Sql, {},
        [](FOGSQLiteWorldStore& Store, FString& Error) { return Store.ValidateLocationTerritoryCoverage0020(Error); }},
    {21, TEXT("exact_skill_state_observation"), Migration0021Sql, {},
        [](FOGSQLiteWorldStore& Store, FString& Error) { return Store.ValidateSkillStateObservation0021(Error); }},
    {22, TEXT("knowledge_owner_continuation"),
        TEXT("CREATE INDEX IF NOT EXISTS idx_knowledge_owner_page ON knowledge_facts(owner_entity_id,updated_world_tick DESC,fact_key,subject_entity_id); ")
        TEXT("CREATE INDEX IF NOT EXISTS idx_knowledge_owner_subject ON knowledge_facts(owner_entity_id,subject_entity_id,fact_key); "), {}, {}},
};

FString RelatedEntitiesToJson(const TArray<FOGEntityId>& EntityIds)
{
    TArray<FString> Values;
    Values.Reserve(EntityIds.Num());
    for (const FOGEntityId& EntityId : EntityIds)
    {
        Values.Add(FString::Printf(TEXT("\"%s\""), *EntityId.ToString()));
    }

    return FString::Printf(TEXT("[%s]"), *FString::Join(Values, TEXT(",")));
}

bool ParseRelatedEntitiesJson(
    const FString& Json,
    TArray<FOGEntityId>& OutEntityIds,
    FString& OutError)
{
    OutEntityIds.Reset();

    TArray<TSharedPtr<FJsonValue>> Values;
    const TSharedRef<TJsonReader<>> Reader =
        TJsonReaderFactory<>::Create(
            Json.IsEmpty()
                ? TEXT("[]")
                : Json);

    if (!FJsonSerializer::Deserialize(
            Reader,
            Values))
    {
        OutError =
            TEXT("World event related-entity JSON is invalid.");
        return false;
    }

    for (const TSharedPtr<FJsonValue>& Value :
         Values)
    {
        FString Text;
        if (!Value.IsValid() ||
            !Value->TryGetString(Text))
        {
            OutError =
                TEXT("World event related-entity JSON contains a non-string value.");
            return false;
        }

        FGuid Guid;
        if (!FGuid::Parse(
                Text,
                Guid))
        {
            OutError =
                TEXT("World event related-entity JSON contains an invalid entity ID.");
            return false;
        }

        OutEntityIds.Add(
            FOGEntityId(
                Guid));
    }

    return true;
}

bool BindText(sqlite3_stmt* Statement, int32 Index, const FString& Value)
{
    FTCHARToUTF8 Utf8(*Value);
    return sqlite3_bind_text(
        Statement,
        Index,
        Utf8.Get(),
        Utf8.Length(),
        SQLITE_TRANSIENT) == SQLITE_OK;
}

FString ColumnText(sqlite3_stmt* Statement, int32 Column)
{
    const unsigned char* Text = sqlite3_column_text(Statement, Column);
    return Text ? UTF8_TO_TCHAR(reinterpret_cast<const char*>(Text)) : FString();
}

bool HasWorldFoundationTables(sqlite3* Connection)
{
    sqlite3_stmt* Identity=nullptr;
    const bool Found=sqlite3_prepare_v2(Connection,
        "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name IN ('entities','world_events');",
        -1,&Identity,nullptr)==SQLITE_OK &&
        sqlite3_step(Identity)==SQLITE_ROW && sqlite3_column_int(Identity,0)==2 &&
        sqlite3_step(Identity)==SQLITE_DONE;
    if (Identity) sqlite3_finalize(Identity);
    return Found;
}

// SQLITE_OK from sqlite3_exec(PRAGMA journal_mode=WAL) alone does not
// guarantee that the requested mode was actually selected by SQLite.
bool SinglePragmaEquals(sqlite3* Connection,const char* Query,const TCHAR* Expected)
{
    sqlite3_stmt* Statement=nullptr;
    const bool Matches=sqlite3_prepare_v2(Connection,Query,-1,&Statement,nullptr)==SQLITE_OK &&
        sqlite3_step(Statement)==SQLITE_ROW &&
        ColumnText(Statement,0).Equals(Expected,ESearchCase::IgnoreCase) &&
        sqlite3_step(Statement)==SQLITE_DONE;
    if (Statement) sqlite3_finalize(Statement);
    return Matches;
}

bool AdmitRestoreSource(sqlite3* Connection,int32 MaximumSchema,FString& Error)
{
    // Hold the original read snapshot until backup finishes. Never migrate
    // or checkpoint the recovery source, or admit a different reopened file.
    if (sqlite3_exec(Connection,"BEGIN;",nullptr,nullptr,nullptr)!=SQLITE_OK)
    { Error=TEXT("Cannot pin the original recovery source read transaction."); return false; }
    if (!HasWorldFoundationTables(Connection))
    { Error=TEXT("Restore source does not contain the World foundation tables."); return false; }
    sqlite3_stmt* Ledger=nullptr;
    int32 Version=INDEX_NONE;
    const bool ValidLedger=sqlite3_prepare_v2(Connection,OGSQLiteMigrationLedger::ReadSql,-1,&Ledger,nullptr)==SQLITE_OK &&
        sqlite3_step(Ledger)==SQLITE_ROW && OGSQLiteMigrationLedger::TryReadVersion(Ledger,Version) &&
        sqlite3_step(Ledger)==SQLITE_DONE;
    if (Ledger) sqlite3_finalize(Ledger);
    if (!ValidLedger || Version<=0 || Version>MaximumSchema)
    { Error=TEXT("Restore source has no compatible exact World migration ledger."); return false; }
    if (!SinglePragmaEquals(Connection,"PRAGMA integrity_check;",TEXT("ok")))
    { Error=TEXT("Restore source failed SQLite integrity validation."); return false; }
    return true;
}
}

FOGSQLiteWorldStore::~FOGSQLiteWorldStore()
{
    Close();
}

bool FOGSQLiteWorldStore::Open(const FString& AbsoluteDatabasePath, FString& OutError)
{
    return OpenInternal(AbsoluteDatabasePath, true, OutError);
}

bool FOGSQLiteWorldStore::OpenExisting(const FString& AbsoluteDatabasePath, FString& OutError)
{
    return OpenInternal(AbsoluteDatabasePath, false, OutError);
}
bool FOGSQLiteWorldStore::OpenReadOnlyExisting(const FString& AbsoluteDatabasePath,FString& OutError)
{
    return OpenInternal(AbsoluteDatabasePath,false,OutError,true);
}

bool FOGSQLiteWorldStore::OpenInternal(
    const FString& AbsoluteDatabasePath, bool bAllowCreate, FString& OutError,bool ReadOnly)
{
    Close();
    OutError.Reset();

    if (AbsoluteDatabasePath.IsEmpty())
    {
        OutError = TEXT("Database path is empty.");
        return false;
    }

    const FString ParentDirectory = FPaths::GetPath(AbsoluteDatabasePath);
    if (bAllowCreate && !ParentDirectory.IsEmpty() &&
        !IFileManager::Get().MakeDirectory(*ParentDirectory, true) &&
        !IFileManager::Get().DirectoryExists(*ParentDirectory))
    {
        OutError = FString::Printf(TEXT("Failed to create database directory: %s"), *ParentDirectory);
        return false;
    }

    FTCHARToUTF8 PathUtf8(*AbsoluteDatabasePath);
    const int32 OpenResult = sqlite3_open_v2(
        PathUtf8.Get(),
        &Database,
        (ReadOnly?SQLITE_OPEN_READONLY:SQLITE_OPEN_READWRITE) | SQLITE_OPEN_FULLMUTEX | (bAllowCreate && !ReadOnly ? SQLITE_OPEN_CREATE : 0),
        nullptr);

    if (OpenResult != SQLITE_OK || Database == nullptr)
    {
        OutError = LastError(TEXT("sqlite3_open_v2"));
        Close();
        return false;
    }

    DatabasePath = AbsoluteDatabasePath; bReadOnlyImage=ReadOnly;
    // SQLite normally checkpoints automatically when the last WAL connection
    // closes. Disable that before inspecting a possibly unrelated image.
    // Only the successfully admitted canonical writer may explicitly checkpoint.
    int NoCloseCheckpoint=0;
    if (sqlite3_extended_result_codes(Database,1)!=SQLITE_OK ||
        sqlite3_busy_timeout(Database,5000)!=SQLITE_OK ||
        (!ReadOnly && (sqlite3_db_config(Database,SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE,1,&NoCloseCheckpoint)!=SQLITE_OK ||
                       NoCloseCheckpoint!=1)))
    {
        OutError=LastError(TEXT("Configure World SQLite connection"));
        Close(); return false;
    }

    if (!bAllowCreate)
    {
        // SQLITE_OPEN_READWRITE alone still admits zero-byte or unrelated
        // SQLite files. Check the original World foundations on this same
        // handle before any journal change or migration can initialize it.
        if (!HasWorldFoundationTables(Database))
        {
            OutError = TEXT("Existing SQLite image does not contain the World foundation tables; it was not initialized.");
            Close();
            return false;
        }
    }

    if (ReadOnly)
    {
        if (GetSchemaVersion(OutError)!=LatestSchemaVersion() ||
            !ExecuteSql(TEXT("PRAGMA query_only = ON;"),OutError))
        {
            if (OutError.IsEmpty()) OutError=TEXT("This history requires a compatible application version.");
            Close(); return false;
        }
        return true;
    }
    // This is a new, private writer connection. Bind before migrations and
    // before handing any world-scoped writer access to this store.
    if (sqlite3_commit_hook(Database, &FOGSQLiteWorldStore::VetoUnownedPublication, this) != nullptr)
    {
        OutError = TEXT("The private World writer already had an unexpected publication owner.");
        Close();
        return false;
    }
    if (!ExecuteSql(TEXT("PRAGMA foreign_keys = ON;"), OutError) ||
        !ExecuteSql(TEXT("PRAGMA journal_mode = WAL;"), OutError) ||
        !ExecuteSql(TEXT("PRAGMA synchronous = NORMAL;"), OutError) ||
        !ExecuteSql(TEXT("PRAGMA temp_store = MEMORY;"), OutError))
    {
        Close(); return false;
    }
    if (!SinglePragmaEquals(Database,"PRAGMA foreign_keys;",TEXT("1")) ||
        !SinglePragmaEquals(Database,"PRAGMA main.journal_mode;",TEXT("wal")) ||
        !SinglePragmaEquals(Database,"PRAGMA synchronous;",TEXT("1")))
    {
        OutError=TEXT("SQLite did not admit the required canonical foreign-key, WAL and synchronization modes.");
        Close(); return false;
    }
    if (!EnsureMigrationTable(OutError) ||
        !ApplyMigrations(OutError) ||
        !ExecuteSql(TEXT("CREATE INDEX IF NOT EXISTS idx_presence_local_keyset ON world_presence(location_entity_id,entity_id);"),OutError) ||
        !ExecuteSql(TEXT("CREATE INDEX IF NOT EXISTS idx_entities_kind_keyset ON entities(kind COLLATE NOCASE,id);"),OutError) ||
        !EnsureDirectorRecoveryIndexes(OutError) ||
        !EnsureShipmentDependencyIndexes(OutError) || !EnsurePopulationDependencyIndexes(OutError) ||
        !EnsureExplorationContactIndexes(OutError) ||
        !EnsureConstructionWorkIndexes(OutError) ||
        !EnsureMerchantStockIndexes(OutError) ||
        !EnsureIssuedOrderIndexes(OutError) ||
        !EnsureSettlementProgramIndex(OutError))
    {
        Close();
        return false;
    }

    // The historical package primary key covers only forward edges. Keep
    // reverse traversal off unrelated package manifests; never modify a
    // read-only recovery image or a historical migration script.
    if (!ExecuteSql(TEXT("CREATE INDEX IF NOT EXISTS idx_package_dependencies_by_requirement "
        "ON package_dependencies(dependency_package_id,package_id);"),OutError))
    {
        Close();
        return false;
    }
    bCanonicalWritableConnection=true;
    UE_LOG(LogOfflineGame, Log, TEXT("Opened authoritative world database: %s"), *DatabasePath);
    return true;
}

bool FOGSQLiteWorldStore::TryReadDataVersion(int64& OutVersion) const
{
    sqlite3_stmt* Statement = nullptr;
    if (sqlite3_prepare_v2(Database, "PRAGMA main.data_version;", -1, &Statement, nullptr) != SQLITE_OK)
    {
        if (Statement) sqlite3_finalize(Statement);
        return false;
    }
    const bool bRow = sqlite3_step(Statement) == SQLITE_ROW && sqlite3_column_type(Statement, 0) == SQLITE_INTEGER;
    const int64 Version = bRow ? sqlite3_column_int64(Statement, 0) : 0;
    const bool bRead = bRow && sqlite3_step(Statement) == SQLITE_DONE;
    sqlite3_finalize(Statement);
    if (bRead) OutVersion = Version;
    return bRead;
}

bool FOGSQLiteWorldStore::TryGetCanonicalReadStamp(FOGCanonicalReadStamp& Out) const
{
    Out={};
    if (!Database || bTransactionActive || !sqlite3_get_autocommit(Database)) return false;
    FString FileError;
    if (!OwnsOpenedWorldFile(FileError)) return false;
    Out.DatabaseEpoch=DatabaseReadEpoch;
    // SQLite counts even rolled-back local changes. That conservatively invalidates
    // cached projections but never grants uncommitted canonical state.
    if (!TryReadDataVersion(Out.DataVersion)) { Out={}; return false; }
    Out.LocalChanges=sqlite3_total_changes64(Database);
    return true;
}

bool FOGSQLiteWorldStore::TryGetActiveTransactionReadStamp(FOGCanonicalReadStamp& Out) const
{
    Out={};
    if (!Database || !bTransactionActive || TransactionDepth<=0 ||
        sqlite3_get_autocommit(Database)) return false;
    FString FileError;
    if (!OwnsOpenedWorldFile(FileError)) return false;
    Out.DatabaseEpoch=DatabaseReadEpoch;
    if (!TryReadDataVersion(Out.DataVersion)) { Out={}; return false; }
    Out.LocalChanges=sqlite3_total_changes64(Database);
    Out.TransactionEpoch=TransactionReadEpoch;
    Out.TransactionDepth=TransactionDepth;
    return true;
}

bool FOGSQLiteWorldStore::TryGetActiveTransactionFrame(FOGCanonicalTransactionFrame& Out) const
{
    Out={};
    if (!Database || !bTransactionActive || TransactionDepth<=0 ||
        TransactionFrameIds.Num()!=TransactionDepth || sqlite3_get_autocommit(Database)) return false;
    Out.DatabaseEpoch=DatabaseReadEpoch;
    Out.FrameId=TransactionFrameIds.Last();
    Out.Depth=TransactionDepth;
    return true;
}

void FOGSQLiteWorldStore::Close()
{
    ++DatabaseReadEpoch;
    bPublishingCheckedRoot=false;
    bRollbackOnlyRoot=false;
    PendingCommittedEvents.Reset(); EventSavepoints.Reset(); TransactionFrameIds.Reset();
    if (Database)
    {
        if (!sqlite3_get_autocommit(Database))
        {
            const int Result=sqlite3_exec(Database,"ROLLBACK;",nullptr,nullptr,nullptr);
            if (Result!=SQLITE_OK)
                UE_LOG(LogOfflineGame,Warning,TEXT("World close could not roll back its SQLite scope (%d)."),Result);
        }
        bTransactionActive=false;
        TransactionDepth=0;
        // Never explicitly checkpoint a rejected image or a stale file
        // identity. Checkpoint already verifies actual autocommit and ownership.
        if (bCanonicalWritableConnection && !bReadOnlyImage && sqlite3_get_autocommit(Database))
        {
            FString Error;
            if (!Checkpoint(Error))
                UE_LOG(LogOfflineGame,Warning,TEXT("World close retained its WAL: %s"),*Error);
        }
        // close_v2 may outlive this instance while SQLite retires handles.
        // Never leave a borrowed callback pointer in a deferred connection.
        if (!bReadOnlyImage) sqlite3_commit_hook(Database, nullptr, nullptr);
        sqlite3_close_v2(Database);
    }
    Database=nullptr;
    bReadOnlyImage=false;
    bCanonicalWritableConnection=false;
    bTransactionActive=false;
    DatabasePath.Reset();
    TransactionDepth=0;
}

bool FOGSQLiteWorldStore::ExecuteSql(const FString& Sql, FString& OutError) const
{
    if (Database == nullptr)
    {
        OutError = TEXT("Database is not open.");
        return false;
    }

    FTCHARToUTF8 SqlUtf8(*Sql);
    char* ErrorMessage = nullptr;
    const int32 Result = sqlite3_exec(Database, SqlUtf8.Get(), nullptr, nullptr, &ErrorMessage);
    if (Result != SQLITE_OK)
    {
        const FString Detail = ErrorMessage
            ? UTF8_TO_TCHAR(ErrorMessage)
            : UTF8_TO_TCHAR(sqlite3_errmsg(Database));

        if (ErrorMessage)
        {
            sqlite3_free(ErrorMessage);
        }

        OutError = FString::Printf(TEXT("SQLite execution failed (%d): %s"), Result, *Detail);
        return false;
    }

    OutError.Reset();
    return true;
}

bool FOGSQLiteWorldStore::EnsureMigrationTable(FString& OutError)
{
    return ExecuteSql(
        TEXT("CREATE TABLE IF NOT EXISTS schema_migrations (")
        TEXT("version INTEGER PRIMARY KEY,")
        TEXT("name TEXT NOT NULL,")
        TEXT("applied_at_utc TEXT NOT NULL);"),
        OutError);
}

int32 FOGSQLiteWorldStore::GetSchemaVersion(FString& OutError) const
{
    OutError.Reset();
    if (Database == nullptr)
    {
        OutError = TEXT("Database is not open.");
        return INDEX_NONE;
    }

    sqlite3_stmt* Statement = nullptr;
    if (sqlite3_prepare_v2(Database, OGSQLiteMigrationLedger::ReadSql,
            -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare schema version query"));
        return INDEX_NONE;
    }

    int32 Version = INDEX_NONE;
    if (sqlite3_step(Statement) == SQLITE_ROW)
    {
        if (!OGSQLiteMigrationLedger::TryReadVersion(Statement, Version))
        {
            OutError = TEXT("World migration ledger must contain contiguous exact integer versions starting at 1.");
        }
    }
    else
    {
        OutError = LastError(TEXT("Read schema version"));
    }

    sqlite3_finalize(Statement);
    return Version;
}

int32 FOGSQLiteWorldStore::LatestSchemaVersion()
{
    return Migrations[UE_ARRAY_COUNT(Migrations) - 1].Version;
}

bool FOGSQLiteWorldStore::RunApplicationValidation(
    FString& OutReport,
    FString& OutError) const
{
    OutReport.Reset();
    OutError.Reset();

    if (Database == nullptr)
    {
        OutError = TEXT("Database is not open.");
        return false;
    }

    FString SchemaError;
    const int32 SchemaVersion = GetSchemaVersion(SchemaError);
    if (SchemaVersion == INDEX_NONE)
    {
        OutError = SchemaError;
        return false;
    }

    if (SchemaVersion != LatestSchemaVersion())
    {
        OutError = FString::Printf(
            TEXT("Schema version %d does not match runtime target %d."),
            SchemaVersion,
            LatestSchemaVersion());
        return false;
    }

    sqlite3_stmt* MigrationStatement = nullptr;
    const char* MigrationSql =
        "SELECT COUNT(*), COALESCE(MIN(version), 0), COALESCE(MAX(version), 0) "
        "FROM schema_migrations;";

    if (sqlite3_prepare_v2(
            Database,
            MigrationSql,
            -1,
            &MigrationStatement,
            nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare migration-continuity validation"));
        return false;
    }

    int32 MigrationCount = 0;
    int32 MinimumVersion = 0;
    int32 MaximumVersion = 0;

    if (sqlite3_step(MigrationStatement) == SQLITE_ROW)
    {
        MigrationCount = sqlite3_column_int(MigrationStatement, 0);
        MinimumVersion = sqlite3_column_int(MigrationStatement, 1);
        MaximumVersion = sqlite3_column_int(MigrationStatement, 2);
    }
    else
    {
        OutError = LastError(TEXT("Read migration-continuity validation"));
        sqlite3_finalize(MigrationStatement);
        return false;
    }

    sqlite3_finalize(MigrationStatement);

    if (MigrationCount != LatestSchemaVersion() ||
        MinimumVersion != 1 ||
        MaximumVersion != LatestSchemaVersion())
    {
        OutError = FString::Printf(
            TEXT("Migration ledger is not contiguous (count=%d, min=%d, max=%d, expected=1..%d)."),
            MigrationCount,
            MinimumVersion,
            MaximumVersion,
            LatestSchemaVersion());
        return false;
    }

    sqlite3_stmt* ForeignKeyStatement = nullptr;
    if (sqlite3_prepare_v2(
            Database,
            "PRAGMA foreign_key_check;",
            -1,
            &ForeignKeyStatement,
            nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare foreign-key validation"));
        return false;
    }

    const int32 ForeignKeyStep =
        sqlite3_step(ForeignKeyStatement);
    if (ForeignKeyStep == SQLITE_ROW)
    {
        const FString TableName =
            ColumnText(ForeignKeyStatement, 0);
        const int64 RowId =
            sqlite3_column_int64(ForeignKeyStatement, 1);
        sqlite3_finalize(ForeignKeyStatement);

        OutError = FString::Printf(
            TEXT("Foreign-key validation failed in table %s at row %lld."),
            *TableName,
            static_cast<long long>(RowId));
        return false;
    }

    if (ForeignKeyStep != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Run foreign-key validation"));
        sqlite3_finalize(ForeignKeyStatement);
        return false;
    }

    sqlite3_finalize(ForeignKeyStatement);

    // Migration validators encode durable semantic invariants as well as
    // one-time transform checks. Re-run every reconciled validator on reopened
    // current-schema worlds so backups/recovery never label logically corrupt
    // state as application-valid merely because SQLite itself is healthy.
    if (!ValidateManifestationMigration0007(
            OutError) ||
        !ValidateTerritorySovereigntyMigration0008(
            OutError) ||
        !ValidateDomainHeartMigration0009(
            OutError) ||
        !ValidateProgressionMigration0010(
            OutError) ||
        !ValidateRealityTimeDirectorMigration0011(
            OutError) ||
        !ValidateStrategyMigration0012(
            OutError) ||
        !ValidateItemsKnowledgeCharactersMigration0013(
            OutError) ||
        !ValidatePackagesReportsManagementMigration0014(
            OutError) ||
        !ValidateDomainCoreDurability0015(OutError) ||
        !ValidateCanonicalAuthorityMigration0016(OutError) ||
        !ValidateDomainCoreHistoryMigration0017(OutError) ||
        !ValidateTimeDomainMappingMigration0018(OutError) ||
        !ValidateResourceWalletTimeline0019(OutError) ||
        !ValidateLocationTerritoryCoverage0020(OutError) ||
        !ValidateSkillStateObservation0021(OutError))
    {
        return false;
    }

    FString IntegrityReport;
    if (!RunIntegrityCheck(
            IntegrityReport,
            OutError))
    {
        return false;
    }

    OutReport = FString::Printf(
        TEXT("schema=%d; migrations=%d; foreign_keys=ok; semantic_validators=0007-0021:ok; integrity=%s"),
        SchemaVersion,
        MigrationCount,
        *IntegrityReport);
    return true;
}

bool FOGSQLiteWorldStore::RecordMigration(int32 Version, const TCHAR* Name, FString& OutError)
{
    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO schema_migrations(version, name, applied_at_utc) "
        "VALUES(?, ?, strftime('%Y-%m-%dT%H:%M:%fZ','now'));";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare migration record"));
        return false;
    }

    const FString NameString(Name);
    const bool bBound =
        sqlite3_bind_int(Statement, 1, Version) == SQLITE_OK &&
        BindText(Statement, 2, NameString);

    const bool bSucceeded = bBound && sqlite3_step(Statement) == SQLITE_DONE;
    if (!bSucceeded)
    {
        OutError = LastError(TEXT("Record migration"));
    }

    sqlite3_finalize(Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::ApplyMigrations(FString& OutError)
{
    int32 CurrentVersion = GetSchemaVersion(OutError);
    if (CurrentVersion == INDEX_NONE)
    {
        return false;
    }
    if (CurrentVersion > LatestSchemaVersion())
    {
        OutError = FString::Printf(
            TEXT("World schema %d is newer than this build supports (%d)."),
            CurrentVersion, LatestSchemaVersion());
        return false;
    }

    for (const FOGMigrationDefinition& Migration : Migrations)
    {
        if (Migration.Version <= CurrentVersion)
        {
            continue;
        }

        if (!BeginTransaction(OutError))
        {
            return false;
        }

        bool bMigrationSucceeded =
            ExecuteSql(Migration.Sql, OutError);

        if (bMigrationSucceeded &&
            Migration.DataTransform)
        {
            bMigrationSucceeded =
                Migration.DataTransform(*this, OutError);
        }

        if (bMigrationSucceeded)
        {
            bMigrationSucceeded =
                RecordMigration(
                    Migration.Version,
                    Migration.Name,
                    OutError);
        }

        if (bMigrationSucceeded &&
            Migration.Validate)
        {
            bMigrationSucceeded =
                Migration.Validate(*this, OutError);
        }

        if (bMigrationSucceeded)
        {
            bMigrationSucceeded =
                CommitTransaction(OutError);
        }

        if (!bMigrationSucceeded)
        {
            FString RollbackError;
            RollbackTransaction(RollbackError);
            if (!RollbackError.IsEmpty())
            {
                OutError += FString::Printf(TEXT(" | Rollback error: %s"), *RollbackError);
            }
            return false;
        }

        CurrentVersion = Migration.Version;
        UE_LOG(LogOfflineGame, Log, TEXT("Applied database migration %d (%s)."), Migration.Version, Migration.Name);
    }

    return true;
}

bool FOGSQLiteWorldStore::OwnsOpenedWorldFile(FString& OutError) const
{
    // In WAL mode SQLite can keep operating on an open inode after the
    // canonical pathname has been replaced. Never checkpoint, copy, or
    // commit through a stale handle while the live filename names other bytes.
    int Moved = 0;
    const int Result = sqlite3_file_control(Database, "main", SQLITE_FCNTL_HAS_MOVED, &Moved);
    if ((Result == SQLITE_OK && Moved == 0) ||
        (Result == SQLITE_NOTFOUND && IFileManager::Get().FileExists(*DatabasePath)))
    {
        return true;
    }
    OutError = Result == SQLITE_OK || Result == SQLITE_NOTFOUND
        ? TEXT("The open World database no longer owns its canonical file path.")
        : LastError(TEXT("Verify the open World database file identity"));
    return false;
}

int FOGSQLiteWorldStore::VetoUnownedPublication(void* Context)
{
    // sqlite.org/c3ref/commit_hook.html: non-zero converts commit to rollback.
    // Non-reentrant: no SQLite calls, allocation, callbacks or event delivery.
    // A legacy writer may autocommit only outside *all* logical World scopes.
    // An implicit engine rollback must never grant it fresh publish authority.
    const auto* Store = static_cast<const FOGSQLiteWorldStore*>(Context);
    if (!Store || Store->bReadOnlyImage || Store->bRollbackOnlyRoot) return 1;
    if (!Store->bTransactionActive)
        return (Store->TransactionDepth == 0 && !Store->bPublishingCheckedRoot) ? 0 : 1;
    return (Store->TransactionDepth == 1 && Store->bPublishingCheckedRoot) ? 0 : 1;
}

bool FOGSQLiteWorldStore::BeginTransaction(FString& OutError)
{
    if (bReadOnlyImage)
    { OutError=TEXT("A read-only World image cannot begin a write transaction."); return false; }
    if (bRollbackOnlyRoot && !bTransactionActive)
    { OutError=TEXT("A rollback-only root must end before another transaction can begin."); return false; }
    if (!Database || bTransactionActive != (sqlite3_get_autocommit(Database) == 0))
    {
        OutError = TEXT("Cannot begin a world transaction with missing or inconsistent SQLite ownership.");
        return false;
    }
    if (bTransactionActive)
    {
        if (TransactionDepth <= 0 || TransactionDepth == MAX_int32 ||
            TransactionFrameIds.Num() != TransactionDepth || EventSavepoints.Num() != TransactionDepth)
        {
            OutError = TEXT("World-store transaction depth is invalid.");
            return false;
        }
        const FString Sql = FString::Printf(TEXT("SAVEPOINT og_world_tx_%d;"), TransactionDepth + 1);
        if (!ExecuteSql(Sql, OutError)) return false;
        ++TransactionDepth; ++TransactionReadEpoch; EventSavepoints.Add(PendingCommittedEvents.Num());
        TransactionFrameIds.Add(TransactionReadEpoch);
        return true;
    }
    if (!OwnsOpenedWorldFile(OutError)) return false;
    if (!ExecuteSql(TEXT("BEGIN IMMEDIATE;"), OutError)) return false;
    PendingCommittedEvents.Reset(); EventSavepoints.Reset(); EventSavepoints.Add(0);
    bTransactionActive = true;
    ++TransactionReadEpoch;
    TransactionDepth = 1;
    TransactionFrameIds.Reset(); TransactionFrameIds.Add(TransactionReadEpoch);
    return true;
}

bool FOGSQLiteWorldStore::CommitTransaction(FString& OutError)
{
    if (!bTransactionActive || TransactionDepth <= 0)
    {
        OutError = TEXT("No active world-store transaction to commit.");
        return false;
    }
    if (!Database || sqlite3_get_autocommit(Database) ||
        TransactionFrameIds.Num() != TransactionDepth || EventSavepoints.Num() != TransactionDepth)
    {
        OutError = TEXT("World transaction was aborted or lost its SQLite scope before commit.");
        return false;
    }
    if (TransactionDepth > 1)
    {
        const FString Sql = FString::Printf(TEXT("RELEASE SAVEPOINT og_world_tx_%d;"), TransactionDepth);
        if (!ExecuteSql(Sql, OutError)) return false;
        --TransactionDepth; ++TransactionReadEpoch; if (!EventSavepoints.IsEmpty()) EventSavepoints.Pop();
        TransactionFrameIds.Pop();
        return true;
    }
    if (bRollbackOnlyRoot)
    { OutError=TEXT("The rollback-only native preview cannot commit or publish its outer transaction."); return false; }
    if (!OwnsOpenedWorldFile(OutError)) return false;
    {
        TGuardValue<bool> Permit(bPublishingCheckedRoot,true);
        if (!ExecuteSql(TEXT("COMMIT;"), OutError)) return false;
    }
    bTransactionActive = false;
    TransactionDepth = 0; EventSavepoints.Reset(); TransactionFrameIds.Reset();
    auto Events=MoveTemp(PendingCommittedEvents); PendingCommittedEvents.Reset();
    if (CommittedFeed && !Events.IsEmpty()) CommittedFeed->Broadcast(Events);
    return true;
}

bool FOGSQLiteWorldStore::RollbackTransaction(FString& OutError)
{
    if (bRollbackOnlyRoot && (!Database || !bTransactionActive || sqlite3_get_autocommit(Database) || TransactionDepth<=1))
    {
        // Only the preview owner can end its outer scope. Closing it here
        // would expose later legacy writes to SQLite autocommit before the
        // owner could detect that a handler lost its transaction frame.
        OutError=TEXT("Only the rollback-only preview owner may discard its outer World transaction.");
        return false;
    }
    // SQLITE_FULL, I/O errors or ON CONFLICT ROLLBACK can unwind every
    // SQLite scope at once. Invalidate all receipts and frame identities
    // immediately, but do not grant autocommit permission while an outer
    // caller still believes it owns an atomic scope. Each owner must unwind
    // its frame. Begin, commit and frame reads already reject the lost scope.
    if (!bTransactionActive || (Database && sqlite3_get_autocommit(Database)))
    {
        OutError.Reset();
        if (bTransactionActive) ++TransactionReadEpoch;
        PendingCommittedEvents.Reset(); EventSavepoints.Reset(); TransactionFrameIds.Reset();
        TransactionDepth = bTransactionActive && TransactionDepth > 1 ? TransactionDepth - 1 : 0;
        bTransactionActive = TransactionDepth > 0;
        return true;
    }
    if (TransactionDepth > 1)
    {
        if (EventSavepoints.Num() != TransactionDepth || TransactionFrameIds.Num() != TransactionDepth)
        {
            OutError = TEXT("World transaction savepoint stack is inconsistent before rollback.");
            return false;
        }
        // ROLLBACK TO leaves the savepoint open. Discard its receipts as
        // soon as SQLite rewinds, even if the following release fails.
        const FString RollbackSql = FString::Printf(
            TEXT("ROLLBACK TO SAVEPOINT og_world_tx_%d;"), TransactionDepth);
        if (!ExecuteSql(RollbackSql, OutError)) return false;
        PendingCommittedEvents.SetNum(EventSavepoints.Last());
        ++TransactionReadEpoch;
        const FString ReleaseSql = FString::Printf(
            TEXT("RELEASE SAVEPOINT og_world_tx_%d;"), TransactionDepth);
        if (!ExecuteSql(ReleaseSql, OutError)) return false;
        EventSavepoints.Pop(); TransactionFrameIds.Pop();
        --TransactionDepth;
        return true;
    }
    if (!ExecuteSql(TEXT("ROLLBACK;"), OutError)) return false;
    bTransactionActive = false;
    TransactionDepth = 0; PendingCommittedEvents.Reset(); EventSavepoints.Reset(); TransactionFrameIds.Reset();
    return true;
}

bool FOGSQLiteWorldStore::BeginRollbackOnlyTransaction(FString& OutError)
{
    OutError.Reset();
    if (bRollbackOnlyRoot || !Database || bTransactionActive || !sqlite3_get_autocommit(Database))
    { OutError=TEXT("A rollback-only preview must own a fresh outer World transaction."); return false; }
    if (!BeginTransaction(OutError)) return false;
    bRollbackOnlyRoot=true;
    return true;
}

bool FOGSQLiteWorldStore::EndRollbackOnlyTransaction(FString& OutError)
{
    OutError.Reset();
    if (!bRollbackOnlyRoot)
    { OutError=TEXT("No rollback-only World transaction is owned by this preview."); return false; }
    // Roll back the SQLite root directly. A failed handler may leave nested
    // savepoints or abort SQLite itself; neither permits a release/commit.
    if (Database && !sqlite3_get_autocommit(Database) && !ExecuteSql(TEXT("ROLLBACK;"),OutError))
    {
        // Keep the outer commit prohibition if storage cannot roll back.
        // The caller fails closed; Close also discards this uncommitted scope.
        return false;
    }
    ++TransactionReadEpoch;
    bTransactionActive=false; TransactionDepth=0;
    PendingCommittedEvents.Reset(); EventSavepoints.Reset(); TransactionFrameIds.Reset();
    bRollbackOnlyRoot=false;
    return true;
}


bool FOGSQLiteWorldStore::UpsertEntity(
    const FOGEntityId& EntityId,
    FName Kind,
    int64 CreatedWorldTick,
    const FString& StateJson,
    FString& OutError)
{
    OutError.Reset();
    if (!Database || bTransactionActive != (sqlite3_get_autocommit(Database) == 0))
    {
        OutError = TEXT("Cannot persist a World entity outside its recorded SQLite write scope.");
        return false;
    }
    // Some historical World writers use this API directly in autocommit.
    // They do not pass through the root transaction's file authority gate.
    if (!bTransactionActive && !OwnsOpenedWorldFile(OutError)) return false;
    if (!EntityId.IsValid() || Kind.IsNone())
    {
        OutError = TEXT("Cannot persist an entity without a valid ID and kind.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO entities(id, kind, created_world_tick, revision, state_json) "
        "VALUES(?, ?, ?, 0, ?) "
        "ON CONFLICT(id) DO UPDATE SET "
        "revision = entities.revision + 1, "
        "state_json = excluded.state_json "
        "WHERE entities.kind = excluded.kind COLLATE NOCASE "
        "AND typeof(entities.revision) = 'integer' "
        "AND entities.revision >= 0 AND entities.revision < 9223372036854775807;";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare entity upsert"));
        return false;
    }

    const bool bBound =
        BindText(Statement, 1, EntityId.ToString()) &&
        BindText(Statement, 2, Kind.ToString()) &&
        sqlite3_bind_int64(Statement, 3, CreatedWorldTick) == SQLITE_OK &&
        BindText(Statement, 4, StateJson);

    const bool bExecuted = bBound && sqlite3_step(Statement) == SQLITE_DONE;
    const bool bSucceeded = bExecuted && sqlite3_changes(Database) == 1;
    if (!bSucceeded)
    {
        OutError = bExecuted
            ? TEXT("Canonical entity kind cannot be reassigned, or its revision is not an incrementable exact nonnegative signed 64-bit integer.")
            : LastError(TEXT("Upsert entity"));
    }

    sqlite3_finalize(Statement);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::TryReadEntity(
    const FOGEntityId& EntityId,
    bool& bOutFound,
    FName& OutKind,
    FString& OutStateJson,
    int64& OutRevision,
    FString& OutError) const
{
    bOutFound = false;
    OutKind = NAME_None;
    OutStateJson.Reset();
    OutRevision = 0;
    OutError.Reset();

    sqlite3_stmt* Statement = nullptr;
    const char* Sql = "SELECT kind, state_json, revision FROM entities WHERE id = ?;";
    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare entity read"));
        return false;
    }

    if (!BindText(Statement, 1, EntityId.ToString()))
    {
        OutError = LastError(TEXT("Bind entity read"));
        sqlite3_finalize(Statement);
        return false;
    }

    const int32 StepResult = sqlite3_step(Statement);
    if (StepResult == SQLITE_ROW)
    {
        if (sqlite3_column_type(Statement, 2) != SQLITE_INTEGER ||
            sqlite3_column_int64(Statement, 2) < 0)
        {
            OutError = TEXT("Canonical entity revision is not an exact nonnegative signed 64-bit integer.");
            sqlite3_finalize(Statement);
            return false;
        }
        bOutFound = true;
        OutKind = FName(*ColumnText(Statement, 0));
        OutStateJson = ColumnText(Statement, 1);
        OutRevision = sqlite3_column_int64(Statement, 2);
    }
    else if (StepResult != SQLITE_DONE)
    {
        OutError = LastError(TEXT("Read entity"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListEntityIdsByKind(FName Kind, TArray<FOGEntityId>& Out, FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (!Database || Kind.IsNone())
    { Error=TEXT("Entity discovery requires an open World store and an exact kind."); return false; }
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,"SELECT id FROM entities WHERE kind = ? COLLATE NOCASE ORDER BY id;",-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare entity-kind discovery")); return false; }
    if (!BindText(Statement,1,Kind.ToString()))
    { Error=LastError(TEXT("Bind entity-kind discovery")); sqlite3_finalize(Statement); return false; }
    for (;;)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) break;
        FGuid Id;
        if (Step!=SQLITE_ROW || !FGuid::Parse(ColumnText(Statement,0),Id) || !Id.IsValid())
        { Error=TEXT("Canonical entity-kind discovery encountered an invalid retained identity."); sqlite3_finalize(Statement); Out.Reset(); return false; }
        Out.Emplace(Id);
    }
    sqlite3_finalize(Statement); return true;
}

bool FOGSQLiteWorldStore::ListCivilizationIds(TArray<FOGEntityId>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (!Database) { Error=TEXT("Civilization discovery requires an open World store."); return false; }
    sqlite3_stmt* Statement=nullptr;
    if (sqlite3_prepare_v2(Database,"SELECT civilization_entity_id FROM civilization_state ORDER BY civilization_entity_id;",-1,&Statement,nullptr)!=SQLITE_OK)
    { Error=LastError(TEXT("Prepare civilization discovery")); return false; }
    for (;;)
    {
        const int32 Step=sqlite3_step(Statement);
        if (Step==SQLITE_DONE) break;
        FGuid Id;
        if (Step!=SQLITE_ROW || !FGuid::Parse(ColumnText(Statement,0),Id) || !Id.IsValid())
        { Error=TEXT("Civilization discovery encountered an invalid retained identity."); sqlite3_finalize(Statement); Out.Reset(); return false; }
        Out.Emplace(Id);
    }
    sqlite3_finalize(Statement); return true;
}

bool FOGSQLiteWorldStore::AppendWorldEvent(const FOGWorldEvent& Event, FString& OutError)
{
    if (!Database || bTransactionActive != (sqlite3_get_autocommit(Database) == 0))
    {
        OutError = TEXT("Cannot append a world event outside its recorded SQLite transaction scope.");
        return false;
    }

    if (!bTransactionActive && !OwnsOpenedWorldFile(OutError)) return false;

    if (!Event.EventId.IsValid() || Event.EventType.IsNone() || Event.WorldTick < 0)
    {
        OutError = TEXT("World event requires a valid event ID, event type and nonnegative canonical world tick.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "INSERT INTO world_events("
        "event_id, event_type, world_tick, primary_entity_id, related_entities_json, payload_json, chronicle_eligible"
        ") VALUES(?, ?, ?, ?, ?, ?, ?);";

    if (sqlite3_prepare_v2(Database, Sql, -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare world event insert"));
        return false;
    }

    const FString PrimaryEntity = Event.PrimaryEntity.IsValid()
        ? Event.PrimaryEntity.ToString()
        : FString();

    const FString PersistedPayload = Event.PayloadJson.IsEmpty() ? TEXT("{}") : Event.PayloadJson;
    const bool bBound =
        BindText(Statement, 1, Event.EventId.ToString()) &&
        BindText(Statement, 2, Event.EventType.ToString()) &&
        sqlite3_bind_int64(Statement, 3, Event.WorldTick) == SQLITE_OK &&
        (PrimaryEntity.IsEmpty()
            ? sqlite3_bind_null(Statement, 4) == SQLITE_OK
            : BindText(Statement, 4, PrimaryEntity)) &&
        BindText(Statement, 5, RelatedEntitiesToJson(Event.RelatedEntities)) &&
        BindText(Statement, 6, PersistedPayload) &&
        sqlite3_bind_int(Statement, 7, Event.bChronicleEligible ? 1 : 0) == SQLITE_OK;

    const bool bSucceeded = bBound && sqlite3_step(Statement) == SQLITE_DONE;
    if (!bSucceeded)
    {
        OutError = LastError(TEXT("Append world event"));
    }

    sqlite3_finalize(Statement);
    if (bSucceeded && CommittedFeed)
    {
        // The feed must agree exactly with a subsequent replay from SQLite.
        FOGWorldEvent Published = Event;
        Published.PayloadJson = PersistedPayload;
        if (bTransactionActive) PendingCommittedEvents.Add(MoveTemp(Published));
        else { const TArray<FOGWorldEvent> Batch{MoveTemp(Published)}; CommittedFeed->Broadcast(Batch); }
    }
    return bSucceeded;
}

bool FOGSQLiteWorldStore::DecodeWorldEventRow(
    sqlite3_stmt* Statement, const FOGEntityId& EventId, int32 FirstColumn,
    FOGWorldEvent& OutEvent, FString& OutError) const
{
    if (!OGSQLiteExactInteger::IsExact(Statement, FirstColumn + 1) ||
        !OGSQLiteExactInteger::InRange(Statement, FirstColumn + 5, 0, 1))
    {
        OutError = TEXT("Stored world event contains a noncanonical clock or Chronicle flag.");
        return false;
    }

    FOGWorldEvent Event;
    Event.EventId = EventId;
    Event.EventType = FName(*ColumnText(Statement, FirstColumn));
    Event.WorldTick = sqlite3_column_int64(Statement, FirstColumn + 1);
    const FString PrimaryText = ColumnText(Statement, FirstColumn + 2);
    if (!PrimaryText.IsEmpty())
    {
        FGuid Guid;
        if (!FGuid::Parse(PrimaryText, Guid))
        {
            OutError = TEXT("Stored world event has an invalid primary entity ID.");
            return false;
        }
        Event.PrimaryEntity = FOGEntityId(Guid);
    }

    if (!ParseRelatedEntitiesJson(ColumnText(Statement, FirstColumn + 3), Event.RelatedEntities, OutError))
        return false;

    Event.PayloadJson = ColumnText(Statement, FirstColumn + 4);
    Event.bChronicleEligible = sqlite3_column_int(Statement, FirstColumn + 5) != 0;
    OutEvent = MoveTemp(Event);
    return true;
}

bool FOGSQLiteWorldStore::TryReadWorldEvent(
    const FOGEntityId& EventId,
    bool& bOutFound,
    FOGWorldEvent& OutEvent,
    FString& OutError) const
{
    bOutFound = false;
    OutEvent = FOGWorldEvent();
    OutError.Reset();

    if (!EventId.IsValid())
    {
        OutError =
            TEXT("World-event lookup requires a valid event ID.");
        return false;
    }

    sqlite3_stmt* Statement = nullptr;
    const char* Sql =
        "SELECT event_type, world_tick, primary_entity_id, "
        "related_entities_json, payload_json, chronicle_eligible "
        "FROM world_events WHERE event_id = ?;";

    if (sqlite3_prepare_v2(
            Database,
            Sql,
            -1,
            &Statement,
            nullptr) != SQLITE_OK)
    {
        OutError =
            LastError(
                TEXT("Prepare world-event read"));
        return false;
    }

    if (!BindText(
            Statement,
            1,
            EventId.ToString()))
    {
        OutError =
            LastError(
                TEXT("Bind world-event read"));
        sqlite3_finalize(
            Statement);
        return false;
    }

    const int32 Step =
        sqlite3_step(
            Statement);
    if (Step == SQLITE_ROW)
    {
        bOutFound = DecodeWorldEventRow(Statement, EventId, 0, OutEvent, OutError);
        sqlite3_finalize(Statement);
        return bOutFound;
    }
    else if (Step != SQLITE_DONE)
    {
        OutError =
            LastError(
                TEXT("Read world event"));
        sqlite3_finalize(
            Statement);
        return false;
    }

    sqlite3_finalize(
        Statement);
    return true;
}

bool FOGSQLiteWorldStore::ListWorldEvents(
    const FOGEntityId& EntityFilter,
    FName EventTypeFilter,
    bool bChronicleOnly,
    int32 Limit,
    TArray<FOGWorldEvent>& OutEvents,
    FString& OutError) const
{
    OutEvents.Reset();
    OutError.Reset();

    FOGWorldEventCursor Next;
    return ListWorldEventsPage(EntityFilter, EventTypeFilter, bChronicleOnly, Limit,
        FOGWorldEventCursor(), OutEvents, Next, OutError);
}

bool FOGSQLiteWorldStore::BackupTo(const FString& AbsoluteBackupPath, FString& OutError)
{
    OutError.Reset();
    if (Database == nullptr)
    {
        OutError = TEXT("Database is not open.");
        return false;
    }

    if (bTransactionActive || !sqlite3_get_autocommit(Database))
    {
        OutError = TEXT("Cannot back up an active world-store write transaction.");
        return false;
    }

    if (!OwnsOpenedWorldFile(OutError)) return false;
    if (AbsoluteBackupPath.IsEmpty())
    {
        OutError = TEXT("World backup path is empty.");
        return false;
    }
    for (const TCHAR* Suffix : {TEXT(""), TEXT("-wal"), TEXT("-shm"), TEXT("-journal")})
    {
        if (FPaths::IsSamePath(AbsoluteBackupPath, DatabasePath + Suffix))
        {
            OutError = TEXT("World backup path overlaps the canonical database or a SQLite sidecar.");
            return false;
        }
    }

    const FString ParentDirectory = FPaths::GetPath(AbsoluteBackupPath);
    IFileManager& Files = IFileManager::Get();
    if (!ParentDirectory.IsEmpty() &&
        !Files.MakeDirectory(*ParentDirectory, true) &&
        !Files.DirectoryExists(*ParentDirectory))
    {
        OutError = TEXT("Could not create world backup directory.");
        return false;
    }

    // SQLite owns the destination write transaction. Never unlink the previous
    // recovery image first; an unsuccessful copy must not erase it.

    sqlite3* BackupDatabase = nullptr;
    FTCHARToUTF8 BackupPathUtf8(*AbsoluteBackupPath);
    if (sqlite3_open_v2(
            BackupPathUtf8.Get(),
            &BackupDatabase,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
            nullptr) != SQLITE_OK)
    {
        OutError = TEXT("Failed to open backup database.");
        if (BackupDatabase)
        {
            sqlite3_close_v2(BackupDatabase);
        }
        return false;
    }

    sqlite3_backup* Backup = sqlite3_backup_init(BackupDatabase, "main", Database, "main");
    if (!Backup)
    {
        OutError = UTF8_TO_TCHAR(sqlite3_errmsg(BackupDatabase));
        sqlite3_close_v2(BackupDatabase);
        return false;
    }

    const int32 StepResult = sqlite3_backup_step(Backup, -1);
    const int32 FinishResult = sqlite3_backup_finish(Backup);
    const bool bSucceeded =
        StepResult == SQLITE_DONE &&
        FinishResult == SQLITE_OK;

    if (!bSucceeded)
    {
        OutError = UTF8_TO_TCHAR(sqlite3_errmsg(BackupDatabase));
    }

    sqlite3_close_v2(BackupDatabase);
    return bSucceeded;
}

bool FOGSQLiteWorldStore::RestoreFrom(const FString& AbsoluteBackupPath, FString& OutError)
{
    OutError.Reset();
    if (bReadOnlyImage || !bCanonicalWritableConnection)
    { OutError=TEXT("Restore requires an admitted writable canonical World."); return false; }
    if (Database == nullptr)
    {
        OutError = TEXT("Database is not open.");
        return false;
    }

    if (bTransactionActive || !sqlite3_get_autocommit(Database))
    {
        OutError = TEXT("Cannot restore while a world-store transaction is active.");
        return false;
    }

    if (!OwnsOpenedWorldFile(OutError)) return false;
    for (const TCHAR* Suffix : {TEXT(""), TEXT("-wal"), TEXT("-shm"), TEXT("-journal")})
    {
        if (FPaths::IsSamePath(AbsoluteBackupPath, DatabasePath + Suffix))
        {
            OutError = TEXT("Restore source overlaps the canonical World or a SQLite sidecar.");
            return false;
        }
    }

    sqlite3* BackupDatabase = nullptr;
    FTCHARToUTF8 BackupPathUtf8(*AbsoluteBackupPath);
    if (sqlite3_open_v2(
            BackupPathUtf8.Get(),
            &BackupDatabase,
            SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX,
            nullptr) != SQLITE_OK)
    {
        OutError = TEXT("Failed to open restore source.");
        if (BackupDatabase)
        {
            sqlite3_close_v2(BackupDatabase);
        }
        return false;
    }

    if (!AdmitRestoreSource(BackupDatabase,LatestSchemaVersion(),OutError))
    {
        sqlite3_close_v2(BackupDatabase);
        return false;
    }
    // Backup replaces main in the same connection. An older source may not
    // contain every table until migration; never leave TEMP hooks bound to it.
    if (!RetireStrategicDiscovery(OutError))
    {
        sqlite3_close_v2(BackupDatabase);
        return false;
    }
    sqlite3_backup* Restore = sqlite3_backup_init(Database, "main", BackupDatabase, "main");
    if (!Restore)
    {
        OutError = LastError(TEXT("Initialize restore"));
        sqlite3_close_v2(BackupDatabase);
        return false;
    }

    // Backup APIs need not advance SQLite's local mutation counter.
    ++DatabaseReadEpoch;
    const int32 StepResult = sqlite3_backup_step(Restore, -1);
    const int32 FinishResult = sqlite3_backup_finish(Restore);
    sqlite3_close_v2(BackupDatabase);

    if (StepResult != SQLITE_DONE || FinishResult != SQLITE_OK)
    {
        OutError = LastError(TEXT("Restore database"));
        return false;
    }

    if (!EnsureMigrationTable(OutError) || !ApplyMigrations(OutError))
    {
        return false;
    }

    return Checkpoint(OutError);
}

bool FOGSQLiteWorldStore::RunIntegrityCheck(FString& OutReport, FString& OutError) const
{
    OutReport.Reset();
    OutError.Reset();

    if (!Database)
    {
        OutError = TEXT("Cannot check integrity without an open World database.");
        return false;
    }
    if (!OwnsOpenedWorldFile(OutError)) return false;

    sqlite3_stmt* Statement = nullptr;
    if (sqlite3_prepare_v2(Database, "PRAGMA integrity_check;", -1, &Statement, nullptr) != SQLITE_OK)
    {
        OutError = LastError(TEXT("Prepare integrity check"));
        return false;
    }

    TArray<FString> Rows;
    bool bHealthy = true;

    while (true)
    {
        const int32 StepResult = sqlite3_step(Statement);
        if (StepResult == SQLITE_ROW)
        {
            const FString Row = ColumnText(Statement, 0);
            Rows.Add(Row);
            if (!Row.Equals(TEXT("ok"), ESearchCase::IgnoreCase))
            {
                bHealthy = false;
            }
            continue;
        }

        if (StepResult == SQLITE_DONE)
        {
            break;
        }

        OutError = LastError(TEXT("Run integrity check"));
        sqlite3_finalize(Statement);
        return false;
    }

    sqlite3_finalize(Statement);
    OutReport = FString::Join(Rows, TEXT("\n"));

    if (!bHealthy)
    {
        OutError = TEXT("SQLite integrity_check reported corruption.");
        return false;
    }

    return true;
}

bool FOGSQLiteWorldStore::Checkpoint(FString& OutError)
{
    OutError.Reset();
    if (!Database || bReadOnlyImage || !bCanonicalWritableConnection || bTransactionActive || !sqlite3_get_autocommit(Database))
    {
        OutError = TEXT("World checkpoint requires an admitted writable store outside a write transaction.");
        return false;
    }

    if (!OwnsOpenedWorldFile(OutError)) return false;
    // The SQL pragma can return SQLITE_OK with a result row saying it was
    // blocked. Call the C API so a failed TRUNCATE cannot be reported as safe.
    const int32 Result = sqlite3_wal_checkpoint_v2(
        Database, "main", SQLITE_CHECKPOINT_TRUNCATE, nullptr, nullptr);
    if (Result != SQLITE_OK)
    {
        OutError = FString::Printf(
            TEXT("World WAL checkpoint failed (%d): %s."),
            Result, *LastError(TEXT("Checkpoint main database")));
        return false;
    }

    return true;
}

FString FOGSQLiteWorldStore::LastError(const TCHAR* Context) const
{
    const FString Detail = Database
        ? UTF8_TO_TCHAR(sqlite3_errmsg(Database))
        : TEXT("database handle is null");

    return FString::Printf(TEXT("%s: %s"), Context, *Detail);
}
