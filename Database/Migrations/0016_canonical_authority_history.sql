-- Restore only history witnessed by an existing canonical unlock event or by
-- an already persisted current sovereignty title. Leave other legacy history intact.
CREATE INDEX IF NOT EXISTS idx_world_events_gacha_unlock_receipt
ON world_events(primary_entity_id, world_tick)
WHERE lower(event_type) = 'gacha.permanently_unlocked';

WITH first_unlock AS (
    SELECT primary_entity_id AS ruler_id, MIN(world_tick) AS unlock_tick
    FROM world_events
    WHERE lower(event_type) = 'gacha.permanently_unlocked'
    AND primary_entity_id IS NOT NULL AND typeof(world_tick) = 'integer' AND world_tick >= 0
    GROUP BY primary_entity_id
)
INSERT INTO ruler_gacha_access(ruler_entity_id, unlocked_world_tick, permanently_unlocked, updated_world_tick)
SELECT ruler_id, unlock_tick, 1, unlock_tick FROM first_unlock WHERE unlock_tick IS NOT NULL
ON CONFLICT(ruler_entity_id) DO UPDATE SET
    qualification_start_world_tick = CASE
        WHEN ruler_gacha_access.qualification_start_world_tick BETWEEN 0 AND excluded.unlocked_world_tick
        THEN ruler_gacha_access.qualification_start_world_tick ELSE NULL END,
    qualification_suspended_world_tick = CASE
        WHEN ruler_gacha_access.qualification_start_world_tick >= 0
        AND ruler_gacha_access.qualification_suspended_world_tick
            BETWEEN ruler_gacha_access.qualification_start_world_tick AND excluded.unlocked_world_tick
        THEN ruler_gacha_access.qualification_suspended_world_tick ELSE NULL END,
    unlocked_world_tick = excluded.unlocked_world_tick,
    permanently_unlocked = 1,
    updated_world_tick = max(ruler_gacha_access.updated_world_tick, excluded.updated_world_tick);

UPDATE ruler_sovereignty_state SET historical_peak_title = lower(current_title)
WHERE (lower(current_title) = 'overlord' AND lower(historical_peak_title) <> 'overlord')
OR (lower(current_title) = 'ruler' AND lower(historical_peak_title) = 'none');

CREATE TRIGGER IF NOT EXISTS retain_gacha_unlock_history
BEFORE UPDATE OF permanently_unlocked, unlocked_world_tick ON ruler_gacha_access
WHEN OLD.permanently_unlocked = 1 AND (
    NEW.permanently_unlocked IS NOT 1 OR NEW.unlocked_world_tick IS NOT OLD.unlocked_world_tick)
BEGIN
    SELECT RAISE(ABORT, 'Permanent gacha access and its original unlock tick are immutable');
END;

CREATE TRIGGER IF NOT EXISTS retain_sovereignty_peak
BEFORE UPDATE OF historical_peak_title ON ruler_sovereignty_state
WHEN (lower(OLD.historical_peak_title) = 'overlord' AND lower(NEW.historical_peak_title) <> 'overlord')
OR (lower(OLD.historical_peak_title) = 'ruler' AND lower(NEW.historical_peak_title) NOT IN ('ruler', 'overlord'))
BEGIN
    SELECT RAISE(ABORT, 'Historical sovereignty peak cannot decrease');
END;

CREATE TRIGGER IF NOT EXISTS retain_war_front_origin
BEFORE UPDATE OF war_entity_id, start_world_tick ON war_fronts
WHEN NEW.war_entity_id IS NOT OLD.war_entity_id OR NEW.start_world_tick IS NOT OLD.start_world_tick
BEGIN
    SELECT RAISE(ABORT, 'War front parent and start tick are immutable');
END;

CREATE TRIGGER IF NOT EXISTS validate_war_objective_front_insert
BEFORE INSERT ON war_objectives
WHEN NEW.front_entity_id <> '' AND NOT EXISTS (
    SELECT 1 FROM war_fronts WHERE front_entity_id = NEW.front_entity_id AND war_entity_id = NEW.war_entity_id)
BEGIN
    SELECT RAISE(ABORT, 'War objective front must belong to its War');
END;

CREATE TRIGGER IF NOT EXISTS validate_war_objective_front_update
BEFORE UPDATE OF front_entity_id, war_entity_id ON war_objectives
WHEN NEW.front_entity_id <> '' AND NOT EXISTS (
    SELECT 1 FROM war_fronts WHERE front_entity_id = NEW.front_entity_id AND war_entity_id = NEW.war_entity_id)
BEGIN
    SELECT RAISE(ABORT, 'War objective front must belong to its War');
END;

CREATE TRIGGER IF NOT EXISTS validate_war_order_front_insert
BEFORE INSERT ON war_orders
WHEN NEW.front_entity_id IS NOT NULL AND NOT EXISTS (
    SELECT 1 FROM war_fronts WHERE front_entity_id = NEW.front_entity_id AND war_entity_id = NEW.war_entity_id)
BEGIN
    SELECT RAISE(ABORT, 'War order front must belong to its War');
END;

CREATE TRIGGER IF NOT EXISTS validate_war_order_front_update
BEFORE UPDATE OF front_entity_id, war_entity_id ON war_orders
WHEN NEW.front_entity_id IS NOT NULL AND NOT EXISTS (
    SELECT 1 FROM war_fronts WHERE front_entity_id = NEW.front_entity_id AND war_entity_id = NEW.war_entity_id)
BEGIN
    SELECT RAISE(ABORT, 'War order front must belong to its War');
END;
