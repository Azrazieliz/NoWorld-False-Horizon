"""Execute the actual WorldStore entity UPSERT against SQLite at the integer boundary."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / 'Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.cpp'

class EntityRevisionTests(unittest.TestCase):
    def setUp(self):
        source = SOURCE.read_text(encoding='utf-8')
        method = source.split('bool FOGSQLiteWorldStore::UpsertEntity(', 1)[1]
        method = method.split('bool FOGSQLiteWorldStore::TryReadEntity(', 1)[0]
        literals = re.search(r'const char\* Sql =\s*(.*?);\s*\n', method, re.S).group(1)
        self.sql = ''.join(json.loads(m.group()) for m in re.finditer(r'"(?:\\.|[^"\\])*"', literals))
        self.assertIn('sqlite3_changes(Database) == 1', method)
        self.db = sqlite3.connect(':memory:')
        self.addCleanup(self.db.close)
        self.db.execute('CREATE TABLE entities(id TEXT PRIMARY KEY, kind TEXT, created_world_tick INTEGER, revision INTEGER, state_json TEXT)')
        self.assertEqual(self.write('original'), 1)
        self.assertEqual(self.row(), (0, 'integer', 'original'))

    def write(self, payload):
        return self.db.execute(self.sql, ('entity', 'test', 0, payload)).rowcount

    def row(self):
        return self.db.execute('SELECT revision, typeof(revision), state_json FROM entities').fetchone()

    def test_exact_last_revision_then_reject_without_mutation(self):
        limit = (1 << 63) - 1
        self.db.execute('UPDATE entities SET revision=?', (limit - 1,))
        self.assertEqual(self.write('last valid'), 1)
        self.assertEqual(self.row(), (limit, 'integer', 'last valid'))
        self.assertEqual(self.write('overflow'), 0)
        self.assertEqual(self.row(), (limit, 'integer', 'last valid'))

    def test_invalid_prior_revision_rejected_without_coercion(self):
        for invalid in (-1, float(1 << 63), 1.5, 'not a revision'):
            self.db.execute('UPDATE entities SET revision=?', (invalid,))
            before = self.row()
            self.assertEqual(self.write('forbidden'), 0)
            self.assertEqual(self.row(), before)

if __name__ == '__main__':
    unittest.main()
