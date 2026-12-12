"""Canonical currently-owned Identity constraints in optional native admission."""
import json
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
SRC = ROOT / "Source/OfflineGame/Private"


class OwnedVersionIdentityTests(unittest.TestCase):
    def test_existing_owned_version_identity_is_checked_without_freezing_unowned(self):
        db = sqlite3.connect(":memory:")
        self.addCleanup(db.close)
        db.execute("PRAGMA foreign_keys=ON")
        for path in sorted((ROOT / "Database/Migrations").glob("*.sql")):
            db.executescript(path.read_text(encoding="utf-8"))
        db.executemany("INSERT INTO entities(id,kind) VALUES (?,?)",
                       [("r", "ruler"), ("a", "character_manifestation"),
                        ("g", "character_manifestation"), ("z", "character_manifestation")])
        db.executemany("INSERT INTO character_manifestations "
                       "(manifestation_entity_id,owning_ruler_entity_id,identity_content_id,active_version_content_id,lifecycle_state) "
                       "VALUES (?,'r',?,?,?)",
                       [("a", "test:identity_a", "test:version_a", "active"),
                        ("g", "test:identity_g", "test:version_g", "grand"),
                        ("z", "test:identity_z", "test:version_z", "archived")])
        body = (SRC / "Persistence/OGSQLiteWorldStore.Manifestations.cpp").read_text()
        body = body.split("::ValidateOwnedVersionIdentity(", 1)[1]
        literal = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
        sql = "".join(json.loads(s) for s in re.findall(r'"(?:[^"\\]|\\.)*"', literal))
        for version, identity, conflict in (
            ("test:version_a", "test:identity_a", False),
            ("test:version_a", "test:other", True),
            ("test:version_g", "test:other", True),
            ("test:version_z", "test:other", False),
            ("test:unknown", "test:other", False),
        ):
            with self.subTest(version=version, identity=identity):
                self.assertEqual(db.execute(sql, (version, identity)).fetchone() is not None, conflict)

    def test_verified_asset_is_compared_to_owned_evidence_before_native_publication(self):
        provider = (SRC / "Runtime/OGLocallyInstalledPackageProvider.cpp").read_text()
        admit = provider.split("Result.AdmitContent=", 1)[1]
        self.assertLess(admit.index("Validate(Closure,DefinitionPath"), admit.index("LoadSynchronous", admit.index("Validate(Closure,DefinitionPath")))
        self.assertIn("Store.ValidateOwnedVersionIdentity(Definition.Id,Identity,Error)", admit)
        self.assertLess(admit.index("Store.ValidateOwnedVersionIdentity("), admit.index("Library->InstallPackageBundles("))
        host = (SRC / "Runtime/OGOptionalPackageHost.cpp").read_text()
        self.assertLess(host.index("Callbacks.AdmitContent("), host.index("Entry.bContentAdmitted=true"))


class OwnedKitPublicationTests(unittest.TestCase):
    def test_combat_owned_kit_publication_fences_body_source_and_clock(self):
        root = Path(__file__).resolve().parents[3]
        source = (root / "Source/OfflineGame/Private/Runtime/OGGameCoreSubsystem.cpp").read_text()
        body = source.split("::ReadOwnedCharacterSkills(", 1)[1].split("::StartOwnedMechanismEncounter(", 1)[0]
        self.assertIn('Kind!=TEXT("character_manifestation")', body)
        self.assertIn("CanCommandManifestation(RulerId,ManifestationId,Tick,NAME_None,CommandAllowed,OutError)", body)
        self.assertIn("Record.ManifestationId!=ManifestationId || !CommandAllowed", body)
        self.assertIn("Record.AcquisitionWorldTick>Tick", body)
        self.assertIn("Store->TryGetActiveTransactionReadStamp(Stamp)", body)
        self.assertIn("Store->TryGetCanonicalReadStamp(Stamp)", body)
        before, after = body.split("FOGCharacterEffectiveKit::Resolve(", 1)
        self.assertIn("StampForScope(Before)", before)
        self.assertIn("ValidateCurrentVersionAt(*Store,Record,Tick,OutError)", before)
        self.assertIn("!StampForScope(After)", after)
        self.assertIn("After!=Before", after)
        self.assertIn("Candidate.CurrentForm!=Record.ActiveVersionId", after)
        self.assertLess(after.index("Library->GetRevision()!=Revision"), after.index("OutSkills=MoveTemp(Candidate)"))


if __name__ == "__main__":
    unittest.main()
