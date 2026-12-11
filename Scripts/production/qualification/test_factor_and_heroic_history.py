"""Exercise actual guarded Factor and Heroic Record write SQL."""
from pathlib import Path
import json
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
STORE = ROOT / "Source/OfflineGame/Private/Persistence"
MIGRATIONS = ROOT / "Database/Migrations"

def sql(file, name):
    source = (STORE / file).read_text(encoding="utf-8")
    body = source.split("bool FOGSQLiteWorldStore::" + name + "(",1)[1]
    literals = re.search(r"const char\* Sql =\s*(.*?);\s*\n", body, re.S).group(1)
    return "".join(json.loads(x) for x in re.findall(r'"(?:[^"\\]|\\.)*"', literals))

class ProgressionHistoryTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted(MIGRATIONS.glob("*.sql")):
            self.db.executescript(path.read_text(encoding="utf-8"))
        self.db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES(?,'test',0)",
                            [(x,) for x in ("owner","other","factor","record")])

    def changes(self, statement, params):
        self.db.execute(statement, params)
        return self.db.execute("SELECT changes()").fetchone()[0]

    def test_route_completion_cannot_predate_retained_entry_or_acquisition(self):
        acquired = 2 ** 53 + 1
        self.db.execute("INSERT INTO character_manifestations "
                        "(manifestation_entity_id,owning_ruler_entity_id,identity_content_id,active_version_content_id,"
                        " acquisition_world_tick) VALUES('factor','owner','identity','version',?)", (acquired,))
        write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertManifestationRouteNode")
        prefix = ("factor", "route", "node")
        self.assertEqual(self.changes(write, prefix + ("completed", None, acquired - 1, "{}")), 0)
        self.assertEqual(self.changes(write, prefix + ("entered", acquired - 1, None, "{}")), 0)
        self.assertEqual(self.changes(write, prefix + ("entered", acquired + 1, None, "{}")), 1)
        self.assertEqual(self.changes(write, prefix + ("completed", None, acquired, "{}")), 0)
        self.assertEqual(self.changes(write, prefix + ("completed", None, acquired + 1, "{}")), 1)
        self.assertEqual(self.db.execute("SELECT entered_world_tick, completed_world_tick "
                                         "FROM manifestation_route_nodes").fetchone(),
                         (acquired + 1, acquired + 1))

    def test_factor_tick_cannot_be_rewritten_but_growth_remains_possible(self):
        write = sql("OGSQLiteWorldStore.Progression.cpp","UpsertFactorInstance")
        original = ("factor","owner","dragon",None,10,5000,0,5000,1000,"{}")
        self.assertEqual(self.changes(write, original),1)
        updated = list(original)
        updated[4] = 9
        self.assertEqual(self.changes(write,updated),0)
        updated[4],updated[6],updated[8] = 10,8000,2000
        self.assertEqual(self.changes(write,updated),1)
        self.assertEqual(self.db.execute("SELECT acquired_world_tick,maturity_bps,expression_weight_bps FROM factor_instances").fetchone(),(10,8000,2000))

    def test_first_factor_acquisition_proves_existing_owner_and_source(self):
        write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertFactorInstance")
        exact = 2 ** 53 + 1
        self.db.execute("UPDATE entities SET created_world_tick=? WHERE id='other'", (exact,))
        original = ("factor","owner","dragon","other",exact - 1,5000,0,5000,1000,"{}")
        self.assertEqual(self.changes(write, original), 0)
        self.assertEqual(self.changes(write, ("factor","other","dragon",None,exact - 1,5000,0,5000,1000,"{}")), 0)
        accepted = ("factor","owner","dragon","other",exact,5000,0,5000,1000,"{}")
        self.assertEqual(self.changes(write, accepted), 1)
        self.assertEqual(self.db.execute("SELECT source_entity_id,acquired_world_tick FROM factor_instances").fetchone(),
                         ("other", exact))

    def test_factor_cannot_replace_or_retroactively_invent_original_source(self):
        write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertFactorInstance")
        original = ("factor","owner","dragon","owner",10,5000,0,5000,1000,"{}")
        self.assertEqual(self.changes(write, original), 1)
        for replacement in ("other", None):
            candidate = (*original[:3], replacement, *original[4:])
            self.assertEqual(self.changes(write, candidate), 0)
        # Growth/transfer changes do not replace the acquisition source.
        self.assertEqual(self.changes(write, ("factor","other","dragon","owner",10,5000,2000,5000,1000,"{}")), 1)
        self.assertEqual(self.db.execute("SELECT source_entity_id,maturity_bps FROM factor_instances WHERE factor_instance_id='factor'").fetchone(),
                         ("owner",2000))
        without_source = ("record","owner","ambient",None,20,5000,0,5000,1000,"{}")
        self.assertEqual(self.changes(write, without_source), 1)
        self.assertEqual(self.changes(write, without_source), 1)
        self.assertEqual(self.changes(write, (*without_source[:3], "owner", *without_source[4:])), 0)

    def test_class_writer_cannot_backdate_crown_eligibility(self):
        write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertEntityClass")
        self.assertEqual(self.changes(write, ("owner","sword","normal","expressible",10,10,"{}")), 1)
        self.assertEqual(self.changes(write, ("owner","sword","crown","expressible",20,20,"{}")), 1)
        self.assertEqual(self.changes(write, ("owner","sword","crown","expressible",5,15,"{}")), 0)
        self.assertEqual(self.changes(write, ("owner","sword","normal","expressible",0,5,"{}")), 0)
        self.assertEqual(self.db.execute("SELECT attained_tier,recognized_world_tick,updated_world_tick FROM entity_classes").fetchone(),
                         ("crown",10,20))
        seat = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertGrandClassSeat")
        self.assertEqual(self.changes(seat, ("sword","owner",15,"active","{}")), 0)
        self.assertEqual(self.changes(seat, ("sword","owner",20,"active","{}")), 1)

    def test_class_updates_require_acquired_live_manifestation_or_other_valid_owner(self):
        write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertEntityClass")
        exact = 2 ** 53 + 1
        self.db.execute("UPDATE entities SET kind='character_manifestation' WHERE id='factor'")
        state = ("factor", "sword", "crown", "expressible", exact, exact, "{}")
        self.assertEqual(self.changes(write, state), 0)
        self.db.execute("INSERT INTO character_manifestations "
                        "(manifestation_entity_id,owning_ruler_entity_id,identity_content_id,active_version_content_id,"
                        " acquisition_world_tick) VALUES('factor','owner','identity','version',?)", (exact,))
        self.assertEqual(self.changes(write, ("factor","sword","normal","expressible",exact - 1,exact - 1,"{}")), 0)
        self.assertEqual(self.changes(write, state), 1)
        self.db.execute("UPDATE character_manifestations SET lifecycle_state='grand'")
        self.assertEqual(self.changes(write, ("factor","sword","crown","suppressed",exact,exact,"{}")), 1)
        self.db.execute("UPDATE character_manifestations SET lifecycle_state='converged'")
        self.assertEqual(self.changes(write, ("factor","sword","crown","expressible",exact,exact + 1,"{}")), 0)
        self.assertEqual(self.db.execute("SELECT attained_tier,current_expression_state FROM entity_classes").fetchone(),
                         ("crown","suppressed"))

    def test_first_class_recognition_cannot_predate_physical_origin(self):
        write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertEntityClass")
        exact = 2 ** 53 + 1
        self.db.execute("UPDATE entities SET created_world_tick=? WHERE id='owner'", (exact,))
        values = ("owner", "sword", "crown", "expressible")
        self.assertEqual(self.changes(write, (*values, exact - 1, exact + 1, "{}")), 0)
        self.assertEqual(self.changes(write, (*values, exact, exact, "{}")), 1)

        self.db.execute("UPDATE entities SET kind='character_manifestation' WHERE id='factor'")
        self.db.execute("INSERT INTO character_manifestations "
                        "(manifestation_entity_id,owning_ruler_entity_id,identity_content_id,active_version_content_id,"
                        " acquisition_world_tick) VALUES('factor','owner','identity','version',?)", (exact + 1,))
        values = ("factor", "sword", "normal", "expressible")
        self.assertEqual(self.changes(write, (*values, exact, exact + 1, "{}")), 0)
        self.assertEqual(self.changes(write, (*values, exact + 1, exact + 1, "{}")), 1)
        self.assertEqual(self.changes(write, (*values[:3], "suppressed", exact, exact + 2, "{}")), 1)
        self.assertEqual(self.db.execute("SELECT recognized_world_tick, updated_world_tick FROM entity_classes "
                                         "WHERE owner_entity_id='factor'").fetchone(), (exact + 1, exact + 2))

    def test_raw_grand_seat_requires_crown_and_exact_appointment(self):
        write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertGrandClassSeat")
        seat = ("sword", "owner", 20, "active", "{}")
        self.assertEqual(self.changes(write, seat), 0)
        self.db.execute("INSERT INTO entity_classes(owner_entity_id,class_content_id,attained_tier,recognized_world_tick,updated_world_tick) VALUES (?,?,?,?,?)", ("owner","sword","crown",10,21))
        self.assertEqual(self.changes(write, seat), 0)
        admitted = ("sword","owner",21,"active","{}")
        self.assertEqual(self.changes(write, admitted), 1)
        self.assertEqual(self.changes(write, ("sword","owner",22,"active","{}")), 0)
        self.db.execute("UPDATE entity_classes SET updated_world_tick=30")
        self.assertEqual(self.changes(write, (*admitted[:4],'{"mandate":"revised"}')), 1)
        self.assertEqual(self.db.execute("SELECT appointed_world_tick, bearer_entity_id FROM grand_class_seats").fetchone(), (21,"owner"))

    def test_existing_skill_source_cannot_be_backdated_by_raw_writers(self):
        skill = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertEntitySkill")
        self.assertEqual(self.changes(skill, ("owner","sword",20,"learned","{}",20)), 1)
        write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertSkillProvenance")
        source = ("owner", "sword", "training", "project/phase")
        self.assertEqual(self.changes(write, (*source, 30)), 1)
        self.assertEqual(self.changes(write, (*source, 29)), 0)
        self.assertEqual(self.changes(write, (*source, 30)), 1)
        self.assertEqual(self.changes(write, (*source, 31)), 1)
        self.assertEqual(self.db.execute("SELECT source_world_tick FROM skill_provenance").fetchone(), (30,))
        self.assertEqual(self.changes(write, (*source[:3], "older-independent-proof", 15)), 1)

    def test_heroic_death_proof_and_immutable_origin(self):
        self.db.executemany("INSERT INTO world_events(event_id,event_type,world_tick,primary_entity_id) VALUES(?,?,?,?)",
            [("rumor","rumor.heard",9,"owner"),("death","character.death",20,"owner"),("otherdeath","character.death",20,"other"),("laterdeath","character.death",50,"owner")])
        write = sql("OGSQLiteWorldStore.CharacterKnowledge.cpp","UpsertHeroicRecord")
        original = ("record","owner","identity","death",25,"pattern","locked","{}")
        for field,value in ((3,"rumor"),(3,"otherdeath"),(3,"laterdeath"),(3,"absent"),(4,19)):
            candidate = list(original); candidate[field] = value
            self.assertEqual(self.changes(write,candidate),0)
        self.assertEqual(self.changes(write,original),1)
        self.assertEqual(self.changes(write,("factor",*original[1:])),0)
        self.assertEqual(self.changes(write,("factor",original[1],"wrong",*original[3:])),0)
        for field,value in ((2,"wrong"),(4,26)):
            candidate = list(original); candidate[field] = value
            self.assertEqual(self.changes(write,candidate),0)
        self.assertEqual(self.changes(write,(*original[:5],"newpattern","unlocked",'{"evolved":true}')),1)
        self.assertEqual(self.db.execute("SELECT source_world_entity_id,identity_content_id,death_event_id,created_world_tick,pattern_content_id FROM heroic_records").fetchone(),("owner","identity","death",25,"newpattern"))
        self.assertEqual(self.db.execute("SELECT event_type,world_tick FROM world_events WHERE event_id='death'").fetchone(),("character.death",20))

    def test_retired_manifestation_freezes_routes_forms_and_reinforcement(self):
        self.db.execute("INSERT INTO character_manifestations "
                        "(manifestation_entity_id,owning_ruler_entity_id,identity_content_id,active_version_content_id) "
                        "VALUES('factor','owner','identity','version')")
        fixtures = (
            ("UpsertManifestationRouteNode", "manifestation_route_nodes",
             ("factor","route","node","completed",20,21,"{}"),
             ("factor","route","node","inactive",20,None,"{}")),
            ("UpsertManifestationForm", "manifestation_forms",
             ("factor","form","unlocked",20,"{}"), ("factor","form","active",20,"{}")),
            ("UpsertManifestationReinforcement", "manifestation_reinforcement",
             ("factor","max_reinforced",1,22,"{}"), ("factor","reopened",0,23,"{}")),
        )
        for operation, _, admit, _ in fixtures:
            self.assertEqual(self.changes(sql("OGSQLiteWorldStore.Progression.cpp", operation), admit), 1)
        self.db.execute("UPDATE character_manifestations SET lifecycle_state='grand'")
        for operation, _, admit, _ in fixtures:
            self.assertEqual(self.changes(sql("OGSQLiteWorldStore.Progression.cpp", operation), admit), 1)
        self.db.execute("UPDATE character_manifestations SET lifecycle_state='converged'")
        for operation, table, _, change in fixtures:
            before = self.db.execute("SELECT * FROM " + table).fetchall()
            self.assertEqual(self.changes(sql("OGSQLiteWorldStore.Progression.cpp", operation), change), 0)
            self.assertEqual(self.db.execute("SELECT * FROM " + table).fetchall(), before)

    def test_first_reinforcement_must_follow_exact_manifestation_acquisition(self):
        acquired = 2 ** 53 + 1
        self.db.execute("INSERT INTO character_manifestations "
                        "(manifestation_entity_id,owning_ruler_entity_id,identity_content_id,active_version_content_id,"
                        " acquisition_world_tick) VALUES('factor','owner','identity','version',?)", (acquired,))
        write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertManifestationReinforcement")
        self.assertEqual(self.changes(write, ("factor","max_reinforced",1,acquired - 1,"{}")), 0)
        self.assertIsNone(self.db.execute("SELECT updated_world_tick FROM manifestation_reinforcement").fetchone())
        self.assertEqual(self.changes(write, ("factor","ordinary",0,acquired,"{}")), 1)
        self.assertEqual(self.changes(write, ("factor","max_reinforced",1,acquired,"{}")), 1)
        self.assertEqual(self.changes(write, ("factor","reopened",0,acquired + 1,"{}")), 1)
        self.assertEqual(self.db.execute("SELECT max_reinforced,updated_world_tick FROM manifestation_reinforcement").fetchone(),
                         (0,acquired + 1))

    def test_form_unlock_requires_acquired_copy_and_retains_its_initial_date(self):
        self.db.execute("INSERT INTO character_manifestations "
                        "(manifestation_entity_id,owning_ruler_entity_id,identity_content_id,active_version_content_id,"
                        " acquisition_world_tick) VALUES('factor','owner','identity','version',20)")
        write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertManifestationForm")
        self.assertEqual(self.changes(write, ("factor","body","unlocked",19,"{}")), 0)
        self.assertEqual(self.changes(write, ("factor","body","unlocked",20,"{}")), 1)
        self.assertEqual(self.changes(write, ("factor","body","active",19,"{}")), 0)
        self.assertEqual(self.changes(write, ("factor","body","active",21,"{}")), 1)
        self.assertEqual(self.db.execute("SELECT state,unlocked_world_tick FROM manifestation_forms").fetchone(),
                         ("active",20))

    def test_reinforcement_cannot_backdate_a_retained_mastery_state(self):
        self.db.execute("INSERT INTO character_manifestations "
                        "(manifestation_entity_id,owning_ruler_entity_id,identity_content_id,active_version_content_id) "
                        "VALUES('factor','owner','identity','version')")
        write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertManifestationReinforcement")
        self.assertEqual(self.changes(write, ("factor","ordinary",0,20,"{}")), 1)
        self.assertEqual(self.changes(write, ("factor","max_reinforced",1,35,"{}")), 1)
        self.assertEqual(self.changes(write, ("factor","max_reinforced",1,25,"{}")), 0)
        self.assertEqual(self.db.execute("SELECT max_reinforced,updated_world_tick FROM manifestation_reinforcement").fetchone(),
                         (1,35))
        self.assertEqual(self.changes(write, ("factor","reopened",0,40,"{}")), 1)

    def test_npc_promotion_requires_timely_origin_reason_and_retained_history(self):
        write = sql("OGSQLiteWorldStore.CharacterKnowledge.cpp", "UpsertNpcPromotionState")
        self.db.execute("UPDATE entities SET created_world_tick=10,kind='npc' WHERE id='owner'")
        self.db.execute("INSERT INTO world_events(event_id,event_type,world_tick,primary_entity_id) "
                        "VALUES('named-reason','npc.named',20,'owner')")
        self.assertEqual(self.changes(write, ("owner","promoted",9,None,"{}")), 0)
        self.assertEqual(self.changes(write, ("owner","promoted",19,"named-reason","{}")), 0)
        self.assertEqual(self.changes(write, ("owner","promoted",20,"missing","{}")), 0)
        self.assertEqual(self.changes(write, ("owner","promoted",20,"named-reason","{}")), 1)
        self.assertEqual(self.changes(write, ("owner","stale",19,None,"{}")), 0)
        self.assertEqual(self.db.execute("SELECT simulation_tier_content_id,promoted_world_tick,reason_event_id FROM npc_promotion_state").fetchone(),
                         ("promoted",20,"named-reason"))
        self.assertEqual(self.changes(write, ("owner","later",21,None,"{}")), 1)

    def test_heroic_record_death_cannot_predate_source(self):
        write = sql("OGSQLiteWorldStore.CharacterKnowledge.cpp", "UpsertHeroicRecord")
        self.db.execute("UPDATE entities SET created_world_tick=10 WHERE id='owner'")
        self.db.executemany("INSERT INTO world_events(event_id,event_type,world_tick,primary_entity_id) VALUES(?,?,?,?)",
            [("too-early","character.death",9,"owner"),("death","character.death",20,"owner")])
        original = ("record","owner","identity","death",25,"pattern","locked","{}")
        self.assertEqual(self.changes(write, (*original[:3], "too-early", *original[4:])), 0)
        self.assertEqual(self.changes(write, original), 1)
        self.assertEqual(self.db.execute("SELECT death_event_id,gacha_access_state FROM heroic_records").fetchone(),
                         ("death","locked"))


    def test_grand_admission_requires_live_crown_with_canonical_origin(self):
        write = sql("OGSQLiteWorldStore.Progression.cpp", "UpsertGrandClassSeat")
        self.db.execute("UPDATE entities SET created_world_tick=14 WHERE id='owner'")
        self.db.execute("UPDATE entities SET kind='character_manifestation' WHERE id='other'")
        self.db.executemany("INSERT INTO entity_classes "
                            "(owner_entity_id,class_content_id,attained_tier,recognized_world_tick,updated_world_tick) "
                            "VALUES(?,?,'crown',5,5)", [("owner","sword"),("other","shield"),("other","bow")])
        self.assertEqual(self.changes(write, ("sword","owner",13,"active","{}")), 0)
        self.assertEqual(self.changes(write, ("sword","owner",14,"active","{}")), 1)
        self.assertEqual(self.changes(write, ("shield","other",20,"active","{}")), 0)  # missing typed owner
        self.db.execute("INSERT INTO character_manifestations "
                        "(manifestation_entity_id,owning_ruler_entity_id,identity_content_id,active_version_content_id,acquisition_world_tick) "
                        "VALUES('other','owner','identity','version',21)")
        self.assertEqual(self.changes(write, ("shield","other",20,"active","{}")), 0)
        self.assertEqual(self.changes(write, ("shield","other",21,"active","{}")), 1)
        self.db.execute("UPDATE character_manifestations SET lifecycle_state='grand'")
        self.assertEqual(self.changes(write, ("shield","other",21,"active",'{"mandate":"retained"}')), 1)
        self.db.execute("UPDATE character_manifestations SET lifecycle_state='converged'")
        self.assertEqual(self.changes(write, ("bow","other",23,"active","{}")), 0)
        self.assertEqual(self.changes(write, ("shield","other",21,"active",'{"mandate":"rewrite"}')), 0)
        self.assertEqual(self.db.execute("SELECT mandate_state_json FROM grand_class_seats WHERE class_content_id='shield'").fetchone(),
                         ('{"mandate":"retained"}',))

    def test_world_anchor_is_live_and_cannot_predate_acquisition(self):
        write = sql("OGSQLiteWorldStore.Manifestations.cpp", "SetManifestationAnchor")
        self.db.execute("INSERT INTO character_manifestations "
                        "(manifestation_entity_id,owning_ruler_entity_id,identity_content_id,active_version_content_id,acquisition_world_tick) "
                        "VALUES('factor','owner','identity','version',20)")
        self.db.executemany("INSERT INTO entities(id,kind,created_world_tick) VALUES(?,?,0)",
                            [("claim", "territory_claim"), ("location", "location"), ("territory", "territory")])
        self.db.execute("INSERT INTO locations(location_entity_id,kind) VALUES('location','region')")
        self.db.execute("INSERT INTO territories(territory_entity_id,root_location_entity_id) VALUES('territory','location')")
        self.db.execute("INSERT INTO territory_claims(claim_entity_id,territory_entity_id,ruler_entity_id,"
                        "claim_kind,control_state,claim_start_world_tick,updated_world_tick) "
                        "VALUES('claim','territory','owner','control','effective',10,20)")
        self.assertEqual(self.changes(write, ("territory",19,"factor")), 0)
        self.db.execute("UPDATE character_manifestations SET lifecycle_state='converged'")
        self.assertEqual(self.changes(write, ("territory",20,"factor")), 0)
        self.db.execute("UPDATE character_manifestations SET lifecycle_state='grand'")
        self.assertEqual(self.changes(write, ("territory",20,"factor")), 1)
        self.assertEqual(self.changes(write, ("other-territory",21,"factor")), 0)
        self.assertEqual(self.db.execute("SELECT world_mode_anchor_territory_id,world_mode_anchor_tick FROM character_manifestations").fetchone(),
                         ("territory",20))


if __name__ == "__main__":
    unittest.main()
