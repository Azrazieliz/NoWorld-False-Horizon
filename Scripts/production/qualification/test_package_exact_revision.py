"""Portable SQLite evidence for exact package revision and dependency read domains."""
from pathlib import Path
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Source/OfflineGame/Private/Persistence"


def migration_table(file, name):
    migration = (ROOT / "Database/Migrations" / file).read_text()
    return f"CREATE TABLE IF NOT EXISTS {name}" + migration.split(
        f"CREATE TABLE IF NOT EXISTS {name}", 1
    )[1].split(";", 1)[0] + ";"


class PackageExactRevisionTests(unittest.TestCase):
    def test_existing_sqlite_schema_can_store_unrepresentable_dependencies(self):
        with sqlite3.connect(":memory:") as db:
            db.executescript(migration_table("0001_bootstrap.sql", "content_packages"))
            db.executescript(migration_table("0014_packages_reports_management.sql", "package_dependencies"))
            db.execute("INSERT INTO package_dependencies VALUES ('carrier:my', 'dependency:large', 4294967297)")
            db.execute("INSERT INTO package_dependencies VALUES ('carrier:my', 'dependency:real', 1.5)")
            rows = db.execute("SELECT minimum_version,typeof(minimum_version),CAST(minimum_version AS INTEGER)&4294967295 "
                              "FROM package_dependencies ORDER BY dependency_package_id").fetchall()
            self.assertEqual(rows, [(4294967297, "integer", 1), (1.5, "real", 1)])

    def test_readers_prove_exact_domains_before_narrowing(self):
        production = (SOURCE / "OGSQLiteWorldStore.PackagesReports.cpp").read_text()
        package = production.split("::TryReadContentPackageRecord(", 1)[1].split("::ListContentPackageRecords(", 1)[0]
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 0, 1, MAX_int32)",
                      package.split("sqlite3_column_int(Statement, 0)", 1)[0])
        for column in (2, 3, 4):
            self.assertIn(f"OGSQLiteExactInteger::InRange(Statement, {column}, 0, 1)", package)
        dependency = production.split("::ListPackageDependencies(", 1)[1].split("::UpsertReport(", 1)[0]
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 1, 1, MAX_int32)",
                      dependency.split("sqlite3_column_int(Statement, 1)", 1)[0])
        activation = (SOURCE / "OGSQLiteWorldStore.Content.cpp").read_text()
        activation = activation.split("::IsContentPackageActivated(", 1)[1].split("bOutKnown = true;", 1)[0]
        self.assertIn("OGSQLiteExactInteger::InRange(Statement, 0, 0, 1)", activation)
