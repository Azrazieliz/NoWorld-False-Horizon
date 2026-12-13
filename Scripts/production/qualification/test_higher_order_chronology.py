"""Exercise the actual guarded persistence SQL with an in-memory SQLite DB.
Native service/fixture execution remains a later Unreal qualification obligation.
"""
from pathlib import Path
import json
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = (ROOT / "Source/OfflineGame/Private/Persistence/OGSQLiteWorldStore.Progression.cpp").read_text(encoding="utf-8")
SERVICE = (ROOT / "Source/OfflineGame/Private/Progression/OGHigherOrderProgressionService.cpp").read_text(encoding="utf-8")
GRAND = (ROOT / "Source/OfflineGame/Private/Progression/OGGrandConvergenceService.cpp").read_text(encoding="utf-8")
MIGRATION = (ROOT / "Database/Migrations/0010_progression.sql").read_text(encoding="utf-8")

def body(name):
    return STORE.split("bool FOGSQLiteWorldStore::" + name + "(", 1)[1].split("\nbool FOGSQLiteWorldStore::", 1)[0]

def sql(name):
    literals = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body(name), re.S).group(1)
    return "".join(json.loads(x) for x in re.findall(r'"(?:[^"\\]|\\.)*"', literals))

def table(db, name):
    ddl = re.search(r"CREATE TABLE IF NOT EXISTS " + name + r"\s*\(.*?\n\);", MIGRATION, re.S).group()
    db.execute(ddl)

class HigherOrderChronologyTests(unittest.TestCase):
    def test_irreversible_breakthrough_actual_sql(self):
        with sqlite3.connect(":memory:") as db:
            table(db, "entity_transcendence_state")
            db.execute("CREATE TABLE entities (id TEXT PRIMARY KEY, kind TEXT, created_world_tick INTEGER)")
            db.execute("CREATE TABLE character_manifestations (manifestation_entity_id TEXT PRIMARY KEY, "
                       "lifecycle_state TEXT, acquisition_world_tick INTEGER, current_rarity TEXT)")
            db.execute("INSERT INTO entities VALUES('id', 'character_manifestation', 50)")
            write = sql("UpsertEntityTranscendenceState")
            original = ("id", "unbound", 50, '{"qualified":true}', '{"proof":"real"}', '{}')
            self.assertEqual(db.execute(write, original).rowcount, 0)
            db.execute("INSERT INTO character_manifestations VALUES('id','active',50,'UR')")
            self.assertEqual(db.execute(write, original).rowcount, 0)
            db.execute("UPDATE character_manifestations SET current_rarity='MR'")
            self.assertEqual(db.execute(write, ("id","unbound",49,*original[3:])).rowcount, 0)
            self.assertEqual(db.execute(write, original).rowcount, 1)
            db.execute("INSERT INTO entities VALUES('npc', 'npc', 50)")
            self.assertEqual(db.execute(write, ("npc",*original[1:])).rowcount, 1)
            for column, value in [(1,"absolute"),(2,51),(3,'{}'),(4,'{"proof":"replacement"}')]:
                changed = list(original); changed[column] = value
                self.assertEqual(db.execute(write, changed).rowcount, 0)
                self.assertEqual(db.execute("SELECT * FROM entity_transcendence_state WHERE entity_id='id'").fetchone(), original)
            evolved = (*original[:-1], '{"evolved":true}')
            self.assertEqual(db.execute(write, evolved).rowcount, 1)
            self.assertEqual(db.execute("SELECT * FROM entity_transcendence_state WHERE entity_id='id'").fetchone(), evolved)

    def test_fantasm_grade_and_update_clock_actual_sql(self):
        with sqlite3.connect(":memory:") as db:
            table(db, "manifestation_world_fantasm_state")
            db.execute("CREATE TABLE character_manifestations (manifestation_entity_id TEXT PRIMARY KEY, "
                       "lifecycle_state TEXT, acquisition_world_tick INTEGER, current_rarity TEXT)")
            db.execute("CREATE TABLE entities (id TEXT PRIMARY KEY, kind TEXT, created_world_tick INTEGER)")
            db.execute("INSERT INTO character_manifestations VALUES('id','active',50,'UR')")
            db.execute("INSERT INTO entities VALUES('id','character_manifestation',50)")
            write = sql("UpsertManifestationWorldFantasmState")
            original = ("id","alteration",50,"profile","{}",80)
            self.assertEqual(db.execute(write, original).rowcount, 0)
            db.execute("UPDATE character_manifestations SET current_rarity='MR'")
            self.assertEqual(db.execute(write, ("id","alteration",49,"profile","{}",80)).rowcount, 0)
            db.execute("UPDATE entities SET created_world_tick=51")
            self.assertEqual(db.execute(write, original).rowcount, 0)
            db.execute("UPDATE entities SET kind='npc', created_world_tick=50")
            self.assertEqual(db.execute(write, original).rowcount, 0)
            db.execute("UPDATE entities SET kind='character_manifestation'")
            self.assertEqual(db.execute(write, original).rowcount, 1)
            db.execute("UPDATE entities SET kind='npc'")
            self.assertEqual(db.execute(write, (*original[:-1], 81)).rowcount, 0)
            self.assertEqual(db.execute("SELECT * FROM manifestation_world_fantasm_state").fetchone(), original)
            db.execute("UPDATE entities SET kind='character_manifestation'")
            for col, value in [(1,"negation"),(2,49),(5,79)]:
                changed = list(original); changed[col] = value
                self.assertEqual(db.execute(write, changed).rowcount, 0)
                self.assertEqual(db.execute("SELECT * FROM manifestation_world_fantasm_state").fetchone(), original)
            evolved = (*original[:4], '{"new":true}', 81)
            self.assertEqual(db.execute(write, evolved).rowcount, 1)
            self.assertEqual(db.execute("SELECT * FROM manifestation_world_fantasm_state").fetchone(), evolved)
            db.execute("UPDATE character_manifestations SET lifecycle_state='converged'")
            self.assertEqual(db.execute(write, (*evolved[:-1], 82)).rowcount, 0)
            self.assertEqual(db.execute("SELECT * FROM manifestation_world_fantasm_state").fetchone(), evolved)

    def test_personal_manifestation_preserves_chronology_actual_sql(self):
        with sqlite3.connect(":memory:") as db:
            table(db, "protagonist_world_manifestation_state")
            db.execute("CREATE TABLE entities (id TEXT PRIMARY KEY, kind TEXT, created_world_tick INTEGER)")
            db.execute("INSERT INTO entities VALUES('id', 'npc', 50)")
            write = sql("UpsertProtagonistWorldManifestationState")
            original = ("id",50,"profile",'{"history":1}',"{}",80)
            self.assertEqual(db.execute(write, original).rowcount, 0)
            db.execute("UPDATE entities SET kind='ruler'")
            self.assertEqual(db.execute(write, ("id",49,*original[2:])).rowcount, 0)
            self.assertEqual(db.execute(write, original).rowcount, 1)
            for col, value in [(1,49),(5,79)]:
                changed = list(original); changed[col] = value
                self.assertEqual(db.execute(write, changed).rowcount, 0)
                self.assertEqual(db.execute("SELECT * FROM protagonist_world_manifestation_state").fetchone(), original)
            evolved = ("id",50,"different",'{"history":2}','{"new":true}',81)
            self.assertEqual(db.execute(write, evolved).rowcount, 1)
            self.assertEqual(db.execute("SELECT * FROM protagonist_world_manifestation_state").fetchone(), evolved)

    def test_native_boundaries_and_exact_readers_are_wired(self):
        for name, tokens in {
            "TryReadEntityTranscendenceState":["InRange(Statement, 1, 0, MAX_int64)"],
            "TryReadManifestationWorldFantasmState":["InRange(Statement, 1, 0, MAX_int64)","InRange(Statement, 4, sqlite3_column_int64(Statement, 1), MAX_int64)"],
            "TryReadProtagonistWorldManifestationState":["InRange(Statement, 0, 0, MAX_int64)","InRange(Statement, 4, sqlite3_column_int64(Statement, 0), MAX_int64)"],
            "TryReadCharacterConvergence":["InRange(Statement, 3, 0, MAX_int64)"],
            "ListCharacterConvergenceSources":["InRange(Statement, 2, 0, MAX_int32)"],
        }.items():
            for token in tokens:
                self.assertIn("OGSQLiteExactInteger::"+token, body(name))
        self.assertIn("RequireOutsideCommittedEncounter(Entity,Error)",SERVICE)
        self.assertIn("Copy.ManifestationId!=Entity", SERVICE)
        self.assertIn("Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Tick", SERVICE)
        self.assertIn("ValidateCurrentVersionAt(Store,Copy,Tick,Error)", SERVICE)
        self.assertIn('FName(TEXT("character.development_applied")),Grand', SERVICE)
        self.assertIn("Event.PrimaryEntity != Copy.ManifestationId", SERVICE)
        self.assertIn("if (Event.WorldTick <= Tick) { ReachedTick=true; break; }", SERVICE)
        self.assertIn("HasCopy && !CheckAuthoredMRChronology(Store,Copy,State.BreakthroughWorldTick", SERVICE)
        self.assertIn("!Existing && !CheckAuthoredMRChronology(Store,Copy,State.UnlockedWorldTick", SERVICE)
        self.assertIn('Library->Resolve(TEXT("character_identity"),Copy.IdentityId)',SERVICE)
        self.assertIn('Library->AcquireConsumerInternal(TEXT("character_identity"),Copy.IdentityId,Source,Host,Error,false,Store.IsWriteTransactionActive())',SERVICE)
        self.assertIn("Band.Rarity==Source->Identity.OriginRarity",SERVICE)
        self.assertIn("FOGGate12LocalRulerBootstrap::TryLoad",SERVICE)
        for rarity, fantasm, transcendence in [("R","projection","ascendant"),("SR","projection","ascendant"),("SSR","alteration","unbound"),("UR","materialization","exalted"),("LR","manifestation","transcendent"),("MR","negation","absolute")]:
            self.assertIn(f'{{TEXT("{rarity}"),TEXT("core:world_fantasm.world_{fantasm}"),TEXT("core:transcendence.{transcendence}")}}',SERVICE)
        for name in ("CommitValidatedTranscendence","UnlockOrEvolveWorldFantasm","UnlockOrEvolveProtagonistWorldManifestation"):
            section=SERVICE.split("bool FOGHigherOrderProgressionService::"+name+"(",1)[1].split("\nbool FOGHigherOrderProgressionService::",1)[0]
            self.assertLess(section.index("Store.BeginTransaction"),section.index("CheckOwnedProgression"))
            self.assertIn("Store.RollbackTransaction",section)
        self.assertIn("R.WorldTick>WorldTick",GRAND)
        self.assertIn("ExistingResult.AcquisitionWorldTick>WorldTick",GRAND)
        for subject, evidence in [("SourceId", "LatestSourceVersion"),
                                  ("ExistingResult.ManifestationId", "LatestGrandVersion")]:
            self.assertIn(f'Store.ListWorldEvents({subject},TEXT("character.version_transition"),false,1,{evidence}', GRAND)
            self.assertIn(f'{evidence}[0].WorldTick>WorldTick', GRAND)

if __name__ == "__main__":
    unittest.main()
