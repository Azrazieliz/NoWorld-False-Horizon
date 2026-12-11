"""Verify the SQLite statements used by canonical physical and presentation writers."""

import json
from pathlib import Path
import re
import sqlite3
import unittest


ROOT = Path(__file__).resolve().parents[3]
PERSISTENCE = ROOT / 'Source/OfflineGame/Private/Persistence'


class PresencePresentationChronologyTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(':memory:')
        self.addCleanup(self.db.close)
        migrations = ROOT / 'Database/Migrations'
        for name in ('0001_bootstrap.sql', '0002_character_manifestations.sql',
                     '0003_world_location_state.sql', '0007_manifestation_instances.sql',
                     '0013_items_knowledge_characters.sql'):
            self.db.executescript((migrations / name).read_text(encoding='utf-8'))
        self.db.executemany('INSERT INTO entities(id, kind) VALUES (?, ?)',
                            [('ruler', 'ruler'), ('copy', 'character_manifestation'),
                             ('actor', 'npc'), ('town', 'place'), ('forest', 'place')])
        self.db.executemany('INSERT INTO locations(location_entity_id, kind) VALUES (?, ?)',
                            [('town', 'settlement'), ('forest', 'wilderness')])
        self.db.execute('INSERT INTO character_manifestations(manifestation_entity_id, owning_ruler_entity_id, '
                        'identity_content_id, active_version_content_id) VALUES (?, ?, ?, ?)',
                        ('copy', 'ruler', 'test:identity', 'test:version'))

    def exercise(self, source, method, table, admitted, stale, next_value):
        contents = (PERSISTENCE / source).read_text(encoding='utf-8')
        body = contents.split(f'bool FOGSQLiteWorldStore::{method}(', 1)[1]
        body = body.split('bool FOGSQLiteWorldStore::', 1)[0]
        literals = re.search(r'const char\* Sql =\s*(.*?);\s*\n', body, re.S).group(1)
        sql = ''.join(json.loads(literal) for literal in re.findall(r'"(?:\\.|[^"\\])*"', literals))
        self.assertIn('sqlite3_changes(Database) == 1', body)
        if table == 'manifestation_presentation_state':
            self.db.execute("UPDATE character_manifestations SET acquisition_world_tick=101")
            self.assertEqual(self.db.execute(sql, admitted).rowcount, 0)
            self.db.execute("UPDATE character_manifestations SET acquisition_world_tick=100")
            self.db.execute("UPDATE entities SET kind='npc' WHERE id='copy'")
            self.assertEqual(self.db.execute(sql, admitted).rowcount, 0)
            self.db.execute("UPDATE entities SET kind='character_manifestation',created_world_tick=101 WHERE id='copy'")
            self.assertEqual(self.db.execute(sql, admitted).rowcount, 0)
            self.db.execute("UPDATE entities SET created_world_tick=100 WHERE id='copy'")
            observed = body.index("ValidateCurrentVersionAt(*this,Copy,State.UpdatedWorldTick,OutError)")
            self.assertLess(body.index("BeginTransaction"), observed)
            self.assertLess(observed, body.index("sqlite3_prepare_v2"))
            self.assertLess(body.index("sqlite3_finalize"), body.index("CommitTransaction"))
        self.assertEqual(self.db.execute(sql, admitted).rowcount, 1)
        self.assertEqual(self.db.execute(sql, stale).rowcount, 0)
        self.assertEqual(self.db.execute(f'SELECT * FROM {table}').fetchone(), admitted)
        self.assertEqual(self.db.execute(sql, next_value).rowcount, 1)
        self.assertEqual(self.db.execute(f'SELECT * FROM {table}').fetchone(), next_value)
        if table == 'manifestation_presentation_state':
            self.db.execute("UPDATE character_manifestations SET lifecycle_state='converged'")
            self.assertEqual(self.db.execute(sql, next_value).rowcount, 0)
            self.assertEqual(self.db.execute(f'SELECT * FROM {table}').fetchone(), next_value)
            self.db.execute("UPDATE character_manifestations SET lifecycle_state='grand'")
        for malformed in (0.5, 'unknown', -1):
            self.db.execute(f'UPDATE {table} SET updated_world_tick=?', (malformed,))
            self.assertEqual(self.db.execute(sql, next_value).rowcount, 0)
            self.assertEqual(self.db.execute(f'SELECT updated_world_tick FROM {table}').fetchone(), (malformed,))

    def test_world_presence(self):
        self.exercise('OGSQLiteWorldStore.World.cpp', 'UpsertWorldPresence', 'world_presence',
                      ('actor', 'town', 1, 2, 3, 'ground', 10),
                      ('actor', 'forest', 7, 8, 9, 'air', 9),
                      ('actor', 'forest', 4, 5, 6, 'water', 10))

    def test_world_presence_requires_existing_actor_and_location_at_observation(self):
        contents = (PERSISTENCE / 'OGSQLiteWorldStore.World.cpp').read_text(encoding='utf-8')
        body = contents.split('bool FOGSQLiteWorldStore::UpsertWorldPresence(', 1)[1]
        literals = re.search(r'const char\* Sql =\s*(.*?);\s*\n', body, re.S).group(1)
        sql = ''.join(json.loads(literal) for literal in re.findall(r'"(?:\\.|[^"\\])*"', literals))
        self.db.execute("UPDATE entities SET created_world_tick=8 WHERE id='actor'")
        self.db.execute("UPDATE entities SET created_world_tick=12 WHERE id='forest'")
        self.db.execute("UPDATE character_manifestations SET acquisition_world_tick=14 WHERE manifestation_entity_id='copy'")
        at = lambda actor, place, tick: (actor, place, 1, 2, 3, 'ground', tick)
        self.assertEqual(self.db.execute(sql, at('actor', 'town', 7)).rowcount, 0)
        self.assertEqual(self.db.execute(sql, at('actor', 'town', 8)).rowcount, 1)
        self.assertEqual(self.db.execute(sql, at('actor', 'forest', 11)).rowcount, 0)
        self.assertEqual(self.db.execute(sql, at('actor', 'forest', 12)).rowcount, 1)
        self.assertEqual(self.db.execute(sql, at('copy', 'forest', 13)).rowcount, 0)
        self.assertEqual(self.db.execute(sql, at('copy', 'forest', 14)).rowcount, 1)

    def test_canonical_presence_requires_a_live_exact_manifestation_body(self):
        contents = (PERSISTENCE / 'OGSQLiteWorldStore.World.cpp').read_text(encoding='utf-8')
        body = contents.split('bool FOGSQLiteWorldStore::UpsertWorldPresence(', 1)[1]
        literals = re.search(r'const char\* Sql =\s*(.*?);\s*\n', body, re.S).group(1)
        sql = ''.join(json.loads(literal) for literal in re.findall(r'"(?:\\.|[^"\\])*"', literals))
        at = lambda tick: ('copy', 'town', 1, 2, 3, 'ground', tick)
        self.assertEqual(self.db.execute(sql, at(10)).rowcount, 1)
        self.db.execute("UPDATE character_manifestations SET lifecycle_state='converged'")
        self.assertEqual(self.db.execute(sql, at(11)).rowcount, 0)
        self.assertEqual(self.db.execute("SELECT updated_world_tick FROM world_presence").fetchone(), (10,))
        self.db.execute("UPDATE character_manifestations SET lifecycle_state='grand'")
        self.assertEqual(self.db.execute(sql, at(11)).rowcount, 1)
        self.db.execute("UPDATE entities SET kind='npc' WHERE id='copy'")
        self.assertEqual(self.db.execute(sql, at(12)).rowcount, 0)
        self.db.execute("INSERT INTO entities(id,kind) VALUES ('missing-copy','character_manifestation')")
        self.assertEqual(self.db.execute(sql, ('missing-copy', *at(12)[1:])).rowcount, 0)

    def test_manifestation_presentation(self):
        self.exercise('OGSQLiteWorldStore.Items.cpp', 'UpsertManifestationPresentationState',
                      'manifestation_presentation_state',
                      ('copy', 'first', '{}', '{}', 100),
                      ('copy', 'obsolete', '{}', '{}', 99),
                      ('copy', 'new', '{}', '{}', 101))


if __name__ == '__main__':
    unittest.main()
