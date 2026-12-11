"""Show why a successful SQLite copy and byte hash do not certify a recovery artifact."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

PERSISTENCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Persistence"


class ManualWorldExportTests(unittest.TestCase):
    def test_application_invalid_state_can_survive_a_successful_save_copy(self):
        store = (PERSISTENCE / "OGSQLiteWorldStore.cpp").read_text(encoding="utf-8")
        migration = store.split("Migration0001Sql =", 1)[1].split(
            "static const TCHAR* Migration0002Sql", 1
        )[0]
        sql = "".join(
            json.loads(literal)
            for literal in re.findall(r'TEXT\(("(?:\\.|[^"\\])*")\)', migration)
        )
        source = sqlite3.connect(":memory:")
        recovered = sqlite3.connect(":memory:")
        self.addCleanup(source.close)
        self.addCleanup(recovered.close)
        source.executescript(sql)
        source.execute("PRAGMA foreign_keys=OFF")
        source.execute(
            "INSERT INTO knowledge_facts(owner_entity_id,fact_key,learned_world_tick,updated_world_tick) "
            "VALUES('missing-owner','export-validation-fixture',0,0)"
        )
        source.commit()
        source.backup(recovered)
        self.assertEqual(recovered.execute("PRAGMA integrity_check").fetchall(), [("ok",)])
        self.assertEqual(
            [row[0] for row in recovered.execute("PRAGMA foreign_key_check")],
            ["knowledge_facts"],
        )

        service = (PERSISTENCE / "OGRecoveryCatalogService.cpp").read_text(encoding="utf-8")
        export = service.split("::ExportWorldBackup(", 1)[1].split("::ImportWorldBackup(", 1)[0]
        self.assertLess(export.index("Store.RunApplicationValidation"), export.index("Store.BackupTo"))
        self.assertLess(export.index("Store.BackupTo"), export.index("VerificationStore.RunApplicationValidation"))
        self.assertLess(export.index("VerificationStore.Checkpoint"), export.index("HashFile(DestinationBackupPath)"))
        self.assertLess(export.index("VerificationStore.RunApplicationValidation"), export.index("AddOrUpdateEntry"))


if __name__ == "__main__":
    unittest.main()
