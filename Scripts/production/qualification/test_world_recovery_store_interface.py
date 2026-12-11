"""Portable source checks for recovery calls made through IOGWorldStore."""
from pathlib import Path
import re
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class WorldRecoveryStoreInterface(unittest.TestCase):
    def test_core_recovery_calls_are_declared_on_the_interface_and_sqlite_overrides(self):
        contract = (SOURCE / "Public/Persistence/OGWorldStore.h").read_text()
        implementation = (SOURCE / "Private/Persistence/OGSQLiteWorldStore.h").read_text()
        core = (SOURCE / "Private/Runtime/OGGameCoreSubsystem.cpp").read_text()
        for method in ("OpenExisting", "RunApplicationValidation"):
            self.assertIn(f"WorldStore->{method}(", core)
            self.assertRegex(contract, rf"virtual bool {method}\([^)]*\)\s*(?:const\s*)?\{{")
            self.assertRegex(implementation, rf"bool {method}\([^)]*\)\s*(?:const\s*)?override;")
            default = re.search(rf"virtual bool {method}\([^)]*\)\s*(?:const\s*)?\{{(.*?)\}}",
                                contract, re.S).group(1)
            self.assertIn("return false;", default)
            self.assertNotIn("return Open(", default)
            self.assertNotIn("return RunIntegrityCheck(", default)

    def test_out_of_line_event_row_decoder_has_statement_forward_declaration(self):
        backend = (SOURCE / "Private/Persistence/OGSQLiteWorldStore.h").read_text()
        self.assertLess(backend.index("struct sqlite3_stmt;"), backend.index("bool DecodeWorldEventRow("))
