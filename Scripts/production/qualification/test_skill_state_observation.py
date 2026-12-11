"""Portable SQLite and source authority regressions for exact learned skill state."""
import ast
from pathlib import Path
import re
import sqlite3
import unittest

ROOT = Path(__file__).resolve().parents[3]
MIGRATIONS = ROOT / "Database/Migrations"
SOURCE = ROOT / "Source/OfflineGame/Private"


def sql(text):
    return "".join(ast.literal_eval(s) for s in re.findall(r'"[^"\n]*"', text))


class SkillStateObservation(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.addCleanup(self.db.close)
        self.db.execute("PRAGMA foreign_keys=ON")
        for path in sorted(MIGRATIONS.glob("*.sql")):
            if path.name.startswith("0021"):
                self.ddl = path.read_text()
                break
            self.db.executescript(path.read_text())
        self.db.execute("INSERT INTO entities(id,kind) VALUES ('owner','ruler')")
        self.db.execute("INSERT INTO entity_skills(owner_entity_id,skill_content_id,learned_world_tick) "
                        "VALUES ('owner','legacy',1)")
        self.db.executescript(self.ddl)
        dao = (SOURCE / "Persistence/OGSQLiteWorldStore.Progression.cpp").read_text()
        self.writer = sql(dao.split("::UpsertEntitySkill(",1)[1].split("const char* Sql =",1)[1]
                          .split("if (sqlite3_prepare_v2",1)[0])

    def record(self, skill, learned, state, observed, development="{}"):
        return self.db.execute(self.writer, ("owner", skill, learned, state, development, observed)).rowcount

    def read(self, skill):
        return self.db.execute("SELECT learned_world_tick,current_state,state_observed_world_tick "
                               "FROM entity_skills WHERE skill_content_id=?", (skill,)).fetchone()

    def test_exact_observation_moves_on_state_change_not_idempotent_or_metadata_writes(self):
        at = 2**53 + 1
        self.assertEqual(self.record("modern", at-10, "learned", at-10), 1)
        self.assertEqual(self.record("modern", at+1, "learned", at+1, '{"practice":4}'), 1)
        self.assertEqual(self.read("modern"), (at-10, "learned", at-10))
        self.assertEqual(self.record("modern", at-10, "sealed", at), 1)
        self.assertEqual(self.read("modern"), (at-10, "sealed", at))
        self.assertEqual(self.record("modern", at-10, "learned", at-1), 0)
        self.assertEqual(self.record("modern", at-10, "learned", None), 0)
        self.assertEqual(self.read("modern"), (at-10, "sealed", at))

    def test_legacy_observation_remains_unknown_until_real_change(self):
        self.assertEqual(self.read("legacy"), (1,"learned",None))
        self.assertEqual(self.record("legacy",1,"learned",5),1)
        self.assertEqual(self.read("legacy"), (1,"learned",None))
        self.assertEqual(self.record("legacy",1,"sealed",None),0)
        self.assertEqual(self.record("legacy",1,"sealed",6),1)
        self.assertEqual(self.read("legacy"), (1,"sealed",6))
        with self.assertRaises(sqlite3.IntegrityError):
            self.record("legacy",1,"learned",6.5)

    def test_native_migration_and_portable_ddl_match(self):
        native = (SOURCE / "Persistence/OGSQLiteWorldStore.cpp").read_text()
        embedded = sql(native.split("Migration0021Sql =",1)[1].split("static const FOGMigrationDefinition",1)[0])
        portable = " ".join(line.strip() for line in self.ddl.splitlines()
                            if line.strip() and not line.startswith("--"))
        self.assertEqual(embedded.strip(), portable)

    def test_actual_providers_date_only_new_causal_lifecycle_and_consumers_use_it(self):
        source = (SOURCE / "Progression/OGCharacterProgressionService.cpp").read_text()
        writer, reader = source.split("ReadSkillStateAt(const FOGEntitySkillRecord& Skill",1)
        self.assertIn("HasSource(Recorded, Source) || HasSource(NewSources, Source)",writer)
        self.assertIn("bNewLifecycle ? LatestNewSource.GetValue()",writer)
        self.assertIn("LatestNewSource.GetValue() < LatestEvidenceTick",writer)
        self.assertLess(writer.index("Store.UpsertEntitySkill(Causal"),writer.index("Store.UpsertSkillProvenance(Source"))
        self.assertIn("Skill.StateObservedWorldTick > Tick",reader)
        self.assertIn("Source.SourceWorldTick > Tick",reader)
        for file in ("OGProjectService.cpp","OGDispatchAuthored.cpp","OGEcologyHarvest.cpp"):
            self.assertIn("ReadSkillStateAt(", (SOURCE / "World" / file).read_text())


class ConvergenceSkillObservationTests(unittest.TestCase):
    def test_selected_source_and_continuing_grand_share_the_same_exact_observation(self):
        grand = (ROOT / "Source/OfflineGame/Private/Progression/OGGrandConvergenceService.cpp").read_text(
            encoding="utf-8")
        self.assertIn("Progression.ReadSkillStateAt(Skill,Skill.CurrentState,WorldTick", grand)
        source = grand.split("!CheckSkillSnapshot(Skills)", 1)[1]
        self.assertIn("Need->RequiredSkills", source)
        self.assertIn("!CheckSkillSnapshot(ExistingSkills)", grand)
        self.assertLess(grand.index("!CheckSkillSnapshot(ExistingSkills)"), grand.index("if (!HasSkill(I))"))


class DevelopmentSkillObservationTests(unittest.TestCase):
    def test_paid_development_uses_exact_state_observation_in_quote_and_apply(self):
        source = (ROOT / "Source/OfflineGame/Private/Progression/OGCharacterDevelopmentService.cpp").read_text(
            encoding="utf-8")
        proof = source.split("bool PreviewProgressionRequirements(", 1)[1].split(
            "for (const auto& Need : Definition.RequiredProficiencies)", 1)[0]
        self.assertIn("Progression.ReadSkillStateAt(*Skill,Need.State,AsOfWorldTick.GetValue()", proof)
        self.assertIn("Skill->bHasStateObservedWorldTick ? Skill->StateObservedWorldTick", proof)
        self.assertIn("LexToString(Skill->StateObservedWorldTick)", proof)
        apply = source.split("::Apply(", 1)[1]
        self.assertLess(apply.index("Preview(RulerId, ManifestationId, D, Quote, Error, Tick)"),
                        apply.index("SetResourceBalance("))


class ConstitutionTechniqueAuthorityTests(unittest.TestCase):
    def test_scoped_constitution_applies_exact_skill_clock_to_combat_world_and_live_body(self):
        path = ROOT / "Source/OfflineGame"
        definitions = (path / "Public/Characters/OGCharacterConstitution.h").read_text()
        self.assertIn("friend class FOGFoundationWorldSimulationRuntime;", definitions.split("private:", 1)[1])
        self.assertIn("static bool ResolveInActionTransaction(", definitions.split("private:", 1)[1])
        evaluator = (path / "Private/Characters/OGCharacterConstitution.cpp").read_text()
        self.assertIn("ReadSkillStateAt(Skill,Required,Tick,Matched,Error)", evaluator)
        self.assertIn("if (!(*SkillObserver)(*Skill,C.State,Match,Error)) return false;", evaluator)
        self.assertIn("CachedLibraryRevision==Revision && CachedWorldTick==Tick", evaluator)
        combat = (path / "Private/Runtime/OGGameCoreEncounterDefinitions.cpp").read_text()
        self.assertIn("ResolveInActionTransaction(*Store,Context,Core->GetOptionalPackageHost(),Resolved,Error,WorldTick)", combat)
        world = (path / "Private/Runtime/OGFoundationWorldSimulationRuntime.cpp").read_text()
        self.assertIn("ResolveInActionTransaction(Store, Context, Host, Proof, Error, Tick)", world)
        self.assertIn("ReadMovementAuthority(D, Current.EntityId, InTransaction, Error, Tick, true)", world)


class RulerCommandTechniqueAuthorityTests(unittest.TestCase):
    def test_command_settlement_preparation_and_native_ui_use_exact_current_technique(self):
        path = ROOT / "Source/OfflineGame/Private"
        known = (path / "Combat/OGRulerTurnCommand.cpp").read_text().split("::IsKnownTo(", 1)[1]
        self.assertIn("Row.OwnerEntityId==Ruler && Row.SkillId==RequiredRulerSkill", known)
        self.assertIn("Store,*Skill,RequiredSkillState,WorldTick,bKnown,Error", known)
        actions = (path / "Runtime/OGGameCoreRulerTurnCommands.cpp").read_text()
        self.assertIn("IsKnownTo(Store,Ruler,Tick,bKnown,Error)", actions)
        self.assertIn("ReadRulerTurnCommandsFor(Candidate,Participant,Focus,Views,Error)", actions)
        save = (path / "Combat/OGTurnFormationPresets.cpp").read_text()
        self.assertIn("IsKnownTo(Store,Ruler,Tick,bKnown,Error)", save)
        ui = (path / "UI/OGGate12NativeRulerFormation.cpp").read_text()
        self.assertIn("IsKnownTo(*Store,Session.BoundRulerId,Core->GetCanonicalWorldTick(),bKnown,Error)", ui)
        self.assertIn("IsKnownTo(*Store,FormationRuler,Core->GetCanonicalWorldTick(),bKnown,Error)", ui)


if __name__ == "__main__":
    unittest.main()
