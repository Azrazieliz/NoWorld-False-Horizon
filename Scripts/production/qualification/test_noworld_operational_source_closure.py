"""Verify actual authored source bytes, not native execution or learned competence."""
import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import types
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "Content/Asterion/NoWorld/Sources"
COLLECTION = ROOT / "Content/Asterion/NoWorld/OperationalSources/collection.json"
PIN = "0fdb60ae13975f1c1f4b2d9d5e711a82123082fe"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def chunk_digest(kind, data):
    domain = b"chunk/v1/" + kind.to_bytes(2, "little")
    return sha(b"ASTERION\0SHA256\0" + len(domain).to_bytes(8, "little") +
               domain + len(data).to_bytes(8, "little") + data)


def read(path):
    resolved = (ROOT / path).resolve()
    resolved.relative_to(ROOT)
    return resolved.read_bytes()


class OperationalClosure(unittest.TestCase):
    def test_exact_source_closure(self):
        manifest = json.loads(COLLECTION.read_bytes())
        self.assertEqual(manifest["upstream_commit"], PIN)
        self.assertEqual(manifest["source_input_sha256"], sha((SOURCE / "noworld_operational.py").read_bytes()))
        self.assertEqual(len(manifest["sources"]), 19)
        self.assertEqual(sum(len(x["exports"]) for x in manifest["sources"]), 162)
        self.assertEqual(manifest["materialization"], "not-executed")
        self.assertFalse(manifest["learned_competence_claimed"])
        for entry in manifest["sources"]:
            with self.subTest(source=entry["responsibility"]):
                raw = read(entry["construction_source"])
                self.assertEqual(sha(raw), entry["construction_source_sha256"])
                descriptor = json.loads(raw)
                roots = set(descriptor["ownedRoots"])
                for chunk in descriptor["chunks"]:
                    body = read(chunk["path"])
                    self.assertEqual(len(body), chunk["length"])
                    self.assertEqual(sha(body), chunk["expectedSha256"])
                    digest = chunk_digest(chunk["kind"], body)
                    self.assertEqual(digest, chunk["expectedDigest"])
                    self.assertIn(digest, roots)
                runtime = next(c for c in descriptor["chunks"] if c["path"].endswith("/noworld_runtime_definitions.py"))
                resource = next(o["payload"] for o in descriptor["records"]["objects"].values()
                                if o.get("type") == "owned:source" and o["payload"].get("sha256") == runtime["expectedSha256"])
                self.assertEqual(resource["size"], runtime["length"])
                self.assertEqual(resource["chunks"], [{"bytes": runtime["length"], "chunk": runtime["expectedDigest"], "kind": 6}])
                for export in entry["exports"]:
                    self.assertEqual(sha(read(export["ir"])), export["ir_sha256"])
                    self.assertEqual(sha(read(export["wasm"])), export["wasm_sha256"])

    def test_native_operator_bindings_and_configuration(self):
        spec = importlib.util.spec_from_file_location("noworld_runtime_definitions", SOURCE / "noworld_runtime_definitions.py")
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        ruler = {x["OperatorId"]: x for x in module.actual_operators("ruler_strategy", "ruler")}
        self.assertTrue(ruler["command_actual_military_operation"]["PartySlots"][0]["bAllowCommandedArmy"])
        self.assertEqual(ruler["relocate_commanded_army"]["Effects"][0]["Kind"], "shipment")
        psychology = {x["OperatorId"]: x for x in module.actual_operators("character_psychology", "npc")}
        self.assertTrue(psychology["integrate_accessible_memories"]["PartySlots"][0]["bAllowOwnMemory"])
        self.assertEqual(psychology["apply_own_lifecycle_development"]["Effects"][0]["Kind"], "individual_rule")
        for kind in module.CHARACTERS:
            op = psychology["communicate_identity_to_" + kind]
            self.assertEqual(op["Effects"][0]["Kind"], "knowledge_communicate")
            self.assertEqual(op["Slots"][1]["KnowledgeFactKeys"], ["identity"])
        methods = types.SimpleNamespace(RESPONSIBILITIES={
            "ruler_strategy": ("Individual", "ruler", "strategic_reasoner", "strategic_critic", [], [], [])
        })
        props = module.definition_properties(methods, "ruler_strategy", "ruler")
        self.assertTrue(props["bIncludeOwnMilitaryContext"])
        self.assertIn("world.military_operation", props["ContextContentSystems"])
        self.assertIn("content.semantic_available", module.SUBSCRIPTIONS["independent_content"])
        self.assertNotIn("content.source_admitted", module.SUBSCRIPTIONS["independent_content"])
        self.assertNotIn("begin_individual_intentions", {op["OperatorId"] for op in
            module.actual_operators("independent_content", "intelligence_content_admission")})
        # An isolated fixture verifies that custom operators retain their
        # exact admission systems, and identical production/criticism exports
        # cannot certify themselves. No real credentials or packages used.
        with tempfile.TemporaryDirectory() as tmp:
            package = Path(tmp) / "fixture.asterion"
            package.write_bytes(b"fixture")
            materialized = [{"responsibility": "ruler_strategy",
                "result": {"path": str(package), "sha256": sha(b"fixture"), "namespace": "fixture", "revision": "fixture"},
                "publication": {"trustedKeys": []}}]
            config = {"project_content_root": tmp, "output_root": tmp, "package_id": "fixture",
                "bundle_id": "fixture", "bundle_name": "fixture", "version": "fixture",
                "responsibilities": {"ruler_strategy": {"Operators": [
                    module.operator("fixture", "fixture", "fixture", {}, [], [module.content("resource", "fixture.system")])]}}}
            plan = module.compilation_plan(methods, materialized, config)
            self.assertIn("fixture.system", plan["definitions"][0]["properties"]["ContextContentSystems"])
            config["responsibilities"]["ruler_strategy"]["operative_roles"] = [
                {"Role": role, "Namespace": "same", "Revision": "same", "Operation": "same"}
                for role in ("strategic_reasoner", "strategic_critic")]
            with self.assertRaisesRegex(ValueError, "same exact operative export"):
                module.compilation_plan(methods, materialized, config)
