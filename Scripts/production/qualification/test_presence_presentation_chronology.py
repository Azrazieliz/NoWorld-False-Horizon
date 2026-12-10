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
                     '0003_world_location_state.sql', '0013_items_knowledge_characters.sql'):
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
        self.assertEqual(self.db.execute(sql, admitted).rowcount, 1)
        self.assertEqual(self.db.execute(sql, stale).rowcount, 0)
        self.assertEqual(self.db.execute(f'SELECT * FROM {table}').fetchone(), admitted)
        self.assertEqual(self.db.execute(sql, next_value).rowcount, 1)
        self.assertEqual(self.db.execute(f'SELECT * FROM {table}').fetchone(), next_value)
        for malformed in (0.5, 'unknown', -1):
            self.db.execute(f'UPDATE {table} SET updated_world_tick=?', (malformed,))
            self.assertEqual(self.db.execute(sql, next_value).rowcount, 0)
            self.assertEqual(self.db.execute(f'SELECT updated_world_tick FROM {table}').fetchone(), (malformed,))

    def test_world_presence(self):
        self.exercise('OGSQLiteWorldStore.World.cpp', 'UpsertWorldPresence', 'world_presence',
                      ('actor', 'town', 1, 2, 3, 'ground', 10),
                      ('actor', 'forest', 7, 8, 9, 'air', 9),
                      ('actor', 'forest', 4, 5, 6, 'water', 10))

    def test_manifestation_presentation(self):
        self.exercise('OGSQLiteWorldStore.Items.cpp', 'UpsertManifestationPresentationState',
                      'manifestation_presentation_state',
                      ('copy', 'first', '{}', '{}', 100),
                      ('copy', 'obsolete', '{}', '{}', 99),
                      ('copy', 'new', '{}', '{}', 101))


if __name__ == '__main__':
    unittest.main()
