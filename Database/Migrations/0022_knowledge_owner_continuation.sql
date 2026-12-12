-- Read indexes only: preserve every original fact, spelling, belief and receipt.
CREATE INDEX IF NOT EXISTS idx_knowledge_owner_page
ON knowledge_facts(owner_entity_id, updated_world_tick DESC, fact_key, subject_entity_id);
CREATE INDEX IF NOT EXISTS idx_knowledge_owner_subject
ON knowledge_facts(owner_entity_id, subject_entity_id, fact_key);
