"""Protocol-seam tests only; no Asterion runtime, acquisition, or native content."""
import copy
import hashlib
import os
import stat
from pathlib import Path
import tempfile
import unittest
from contextlib import contextmanager
from unittest.mock import patch

from asterion_content_intake import stage, digest, read_json


class FakeLibrary:
    def __init__(self, *, flaw=None):
        self.flaw = flaw
        self.calls = []
        self.raw = b"NONCANONICAL TEST BYTES"
        self.pin = {"namespace": "root", "revision": "r1"}
        self.sha = hashlib.sha256(self.raw).hexdigest()

    @contextmanager
    def open(self, path, **options):
        self.path = path
        self.options = options
        self.calls.append(("open", copy.deepcopy(options)))
        yield self

    @staticmethod
    def bound_digest(inputs):
        import json
        raw=json.dumps(inputs,sort_keys=True,separators=(",",":")).encode()
        domain=b"derivative-bound-native-input"
        return hashlib.sha256(b"ASTERION/request/v1\0"+len(domain).to_bytes(8,"little")+domain+
                              len(raw).to_bytes(8,"little")+raw).hexdigest()

    def request(self, q):
        self.calls.append((q["method"], copy.deepcopy(q)))
        method = q["method"]
        pin = dict(self.pin)
        if method == "capabilities":
            return dict(pin, protocol="asterion.native/1", authority="VerifiedOriginOnly" if self.flaw == "untrusted" else "Authorized",
                        edit=False, compute=self.options["compute"])
        if method == "verifyClosure":
            return dict(complete=self.flaw != "incomplete", revision=pin["revision"],
                        materializedChunks=2, materializedBytes=37,
                        closure={"complete": True, "chunks":2, "rawBytes":37, "closureDigest":"a"*64,
                                 "roots":["b"*64], "pinsChecked":0, "includeReplay":False, "includeOptional":False},
                        semanticTables=None if self.flaw=="missing-semantic-projection" else
                            {"objects":{"root":"c"*64,"entries":1,"height":1,"nodesRead":1,"complete":True}},
                        report=dict(pin, authority="authorized-for-observation",
                                    implementation="asterion.native-rust-reader/1", signedManifestChunk="d"*64,
                                    mechanismsExecuted=False,domainCompetenceObserved=False))
        if method == "derivativeInvoke":
            bound_roles=[] if self.flaw=="input-not-bound" else list(q["inputs"])
            binding=dict(self.pin,seed=q["seed"],contract="fixture:contract",roles=bound_roles,
                         inputsDigest=("1"*64 if self.flaw=="wrong-input-digest" else
                                       self.bound_digest(q["inputs"])))
            if self.flaw == "numerically-equal-seed":
                binding["seed"] = float(q["seed"])
            handle = dict(pin, id="root:out", resource="root:out", mime="image/png", size=len(self.raw),
                          sha256=self.sha, filename="native.png", outputView=False)
            if self.flaw == "filename-absent":
                del handle["filename"]
            if self.flaw == "view-absent":
                del handle["outputView"]
            if self.flaw == "stale":
                pin["revision"] = "r2"
            objects = [dict(self.pin, id="root:out", object="root:out", type="native:resource", outputView=False)]
            outputs = [dict(self.pin, object="root:semantic", outputView=False)]
            if self.flaw == "alias-type":
                objects[0]["type"] = "native:incorrect"
            if self.flaw == "alias-resource":
                # A second export for the same ID falsely changes its descriptor.
                return dict(pin, published=False, inputBinding=binding,
                            invocation={"fuel": 12}, artifacts=[handle, dict(handle, sha256="0"*64)], objects=objects)
            if self.flaw == "wrong-output-id-namespace":
                outputs[0]["object"]="other:semantic"
            if self.flaw == "unbound-output":
                outputs[0]["namespace"] = "unknown"
            if self.flaw == "malformed-output":
                outputs = ["not a retained handle"]
            if self.flaw == "nested":
                outputs.append({"index": 1, "production": dict(self.pin, published=False, artifacts=[],
                    objects=[dict(self.pin, id="root:nested", object="root:nested", type="native:concept", outputView=False)],
                    outputs=[dict(self.pin, object="root:semantic", outputView=False)])})
            return dict(pin, published=False, inputBinding=binding,
                        invocation={"fuel": 12}, artifacts=[handle], objects=objects, outputs=outputs, state="unaccepted-candidate")
        if method == "nativeExport":
            if self.flaw == "denied":
                raise ValueError("Native export denied")
            return dict(pin, resource="root:out", mime="image/png", size=len(self.raw),
                        sha256=self.sha, published=False, outputView=self.flaw == "wrong-view",
                        **({} if self.flaw == "filename-absent" else {"filename": "native.png"}))
        if method == "nativeQuery":
            rights = {"modes": ["local"] if self.flaw == "rights" else ["local", "export"], "originRevision": "r1",
                      "capturedAt": 5, "effect": "retain-already-computed-output"}
            if self.flaw=="unbound-retained-effect":
                rights["effect"]="arbitrary-mechanism-grant"
            consumption = [] if self.flaw != "unbound" else [{"namespace": "unknown", "revision": "r3", "retention": ["export"]}]
            if self.flaw == "string-rights":
                rights["modes"] = "export-forbidden"
            if self.flaw == "string-retention":
                consumption = [dict(pin,retention="export-forbidden")]
            if self.flaw in ("valid-consumption", "invalid-caller", "invalid-epoch", "missing-lease"):
                consumed=dict(pin,retention=["export"], caller="root",consumerRevision="r1",
                              lease="test-native-lease",lease_epoch=1,generation=0,
                              leaseOperation="query",consistency="historically_verified")
                if self.flaw == "invalid-caller":
                    consumed["consumerRevision"]="unobserved"
                elif self.flaw == "invalid-epoch":
                    consumed["lease_epoch"]=True
                elif self.flaw == "missing-lease":
                    del consumed["lease"]
                consumption=[consumed]
            metadata = ({"mime": "image/png", "size": len(self.raw),
                         "sha256": "0"*64 if self.flaw == "record-descriptor" else self.sha,
                         "filename": "native.png", "state":"candidate", "originRevision":"r1"} if q["id"] == "root:out" else {})
            return dict(pin, complete=True, records=[{"id": q["id"],
                "type": "native:resource" if q["id"] == "root:out" else "native:concept",
                "payload": {"outputRights": rights, "consumption": consumption, **metadata}}])
        if method == "nativeResourceRead":
            raw = self.raw if self.flaw != "corrupt" else b"x" * len(self.raw)
            if self.flaw == "mutation":
                self.path.write_bytes(b"CHANGED SOURCE")
            return dict(pin, resource="root:out", mime="image/png", sha256=self.sha,
                        start=q["start"], end=q["end"], bytes=list(raw[q["start"]:q["end"]]))
        raise AssertionError(q)


class IntakeTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.source = self.root / "source.asterion"
        self.source.write_bytes(b"NONCANONICAL SOURCE")
        self.plan = {"schema": "noworld.asterion.intake/1", "source": {"path": str(self.source),
            "namespace": "root", "revision": "r1", "sha256": digest(self.source)},
            "operation": "fixture", "inputs": {"typed": True}, "seed": 42, "budget": {"work": 100000}}
        self.out = self.root / "candidate"

    def run_stage(self, flaw=None, **options):
        library = FakeLibrary(flaw=flaw)
        receipt = stage(self.plan, library, {"fixture": "key"}, self.out, chunk_bytes=5, **options)
        return receipt, library

    def test_completed_closure_requires_observed_semantic_projection(self):
        with self.assertRaisesRegex(ValueError,"source closure"):
            self.run_stage("missing-semantic-projection")
        self.assertFalse(self.out.exists())

    def test_native_root_handles_must_explicitly_declare_output_view(self):
        with self.assertRaisesRegex(ValueError, "retained output view"):
            self.run_stage("view-absent")
        self.assertFalse(self.out.exists())

    def test_retained_object_id_cannot_cross_the_pinned_producer_namespace(self):
        with self.assertRaisesRegex(ValueError,"namespace"):
            self.run_stage("wrong-output-id-namespace")
        self.assertFalse(self.out.exists())

    def test_native_export_rights_must_identify_already_retained_output(self):
        with self.assertRaisesRegex(ValueError,"export right"):
            self.run_stage("unbound-retained-effect")
        self.assertFalse(self.out.exists())

    def test_candidate_receipt_rejects_late_disk_artifact_replacement(self):
        def replace_artifact():
            produced, = self.out.glob("*.png")
            original = produced.read_bytes()
            # Same extent and same exact filename, but different reviewed bytes.
            produced.write_bytes(bytes(x ^ 1 for x in original))

        with self.assertRaisesRegex(ValueError,"candidate artifact"):
            self.run_stage(runtime_identity={"fixture": True}, verify_runtime=replace_artifact)
        self.assertFalse(self.out.exists())

    def test_candidate_receipt_cannot_bind_a_redirected_artifact(self):
        def redirect_artifact():
            produced, = self.out.glob("*.png")
            foreign = self.root / "different-path.png"
            foreign.write_bytes(produced.read_bytes())
            produced.unlink()
            try:
                produced.symlink_to(foreign)
            except OSError:
                self.skipTest("symlink permission unavailable")

        with self.assertRaisesRegex(ValueError,"candidate artifact"):
            self.run_stage(runtime_identity={"fixture": True}, verify_runtime=redirect_artifact)
        self.assertFalse(self.out.exists())
        self.assertTrue((self.root / "different-path.png").exists())

    def test_exact_native_operations_and_hash_preservation(self):
        receipt, library = self.run_stage(runtime_identity={"fixture": True}, verify_runtime=lambda: None)
        self.assertEqual(receipt, read_json(self.out / "receipt.json"))
        self.assertEqual(receipt["artifacts"][0]["sha256"], digest(self.out / receipt["artifacts"][0]["file"]))
        self.assertFalse(receipt["published"])
        self.assertFalse(receipt["runtime_verified"])
        self.assertEqual([x["record"]["id"] for x in receipt["semantic_records"]], ["root:out", "root:semantic"])
        methods = [method for method, _ in library.calls]
        self.assertEqual(methods.count("derivativeInvoke"), 1)
        self.assertGreater(methods.count("nativeResourceRead"), 1)
        self.assertTrue(all(q["retention"] == "export" for method, q in library.calls if method == "nativeResourceRead"))
        self.assertTrue(all(q["edit"] is False for method, q in library.calls if method == "open"))

    def test_rejects_untrusted_incomplete_stale_denied_unbound_and_corrupt(self):
        for flaw in ("untrusted", "incomplete", "stale", "denied", "rights", "unbound", "corrupt", "mutation"):
            with self.subTest(flaw=flaw):
                with self.assertRaises(ValueError):
                    self.run_stage(flaw)
                self.assertFalse(self.out.exists())
                self.source.write_bytes(b"NONCANONICAL SOURCE")

    def test_only_exact_private_source_bytes_reach_native_open_and_derivation(self):
        original=self.source
        original_bytes=original.read_bytes()
        opens=[]
        class SwappableOriginal(FakeLibrary):
            @contextmanager
            def open(inner, path, **options):
                opens.append(path)
                original.write_bytes(b"transient replacement")
                try:
                    self.assertNotEqual(path,original)
                    self.assertEqual(path.read_bytes(),original_bytes)
                    with super().open(path,**options) as session:
                        yield session
                finally:
                    original.write_bytes(original_bytes)
        receipt=stage(self.plan,SwappableOriginal(),{"fixture":"key"},self.out)
        self.assertEqual(len(opens),2)
        self.assertEqual(opens[0],opens[1])
        self.assertFalse(opens[0].exists())
        self.assertEqual(receipt["sources"][0]["sha256"],hashlib.sha256(original_bytes).hexdigest())
        self.assertTrue((self.out/"receipt.json").is_file())

    def test_native_rights_must_be_explicit_token_lists(self):
        for flaw in ("string-rights", "string-retention"):
            with self.subTest(flaw=flaw):
                output=self.root/flaw
                with self.assertRaises(ValueError):
                    stage(self.plan, FakeLibrary(flaw=flaw), {"fixture": "key"}, output)
                self.assertFalse(output.exists())

    def test_consumed_source_requires_actual_native_recipient_and_lease_witness(self):
        for flaw in ("invalid-caller", "invalid-epoch", "missing-lease"):
            with self.subTest(flaw=flaw):
                output=self.root/flaw
                with self.assertRaisesRegex(ValueError,"dependency.*lineage"):
                    stage(self.plan,FakeLibrary(flaw=flaw),{"fixture":"key"},output)
                self.assertFalse(output.exists())
        receipt,_=self.run_stage("valid-consumption")
        self.assertEqual(receipt["semantic_records"][0]["record"]["payload"]["consumption"][0]["generation"],0)

    def test_rejects_provided_input_dropped_by_native_binding(self):
        with self.assertRaisesRegex(ValueError,"exact retained candidate provenance"):
            self.run_stage("input-not-bound")
        self.assertFalse(self.out.exists())

    def test_rejects_mismatched_independently_reproducible_input_digest(self):
        with self.assertRaisesRegex(ValueError,"bound input digest"):
            self.run_stage("wrong-input-digest")
        self.assertFalse(self.out.exists())

    def test_producer_rejects_seed_type_changed_by_native_binding(self):
        with self.assertRaisesRegex(ValueError, "exact retained candidate provenance"):
            self.run_stage("numerically-equal-seed")
        self.assertFalse(self.out.exists())

    def test_trust_parser_checks_the_exact_bytes_it_decodes(self):
        import asterion_content_intake as intake
        trust = self.root / "trust.json"
        original = b'{"fixture":"approved"}'
        trust.write_bytes(original)
        expected = hashlib.sha256(original).hexdigest()
        self.assertEqual(intake.read_json(trust, expected_sha256=expected), {"fixture": "approved"})
        trust.write_bytes(b'{"fixture":"changed"}')
        with self.assertRaisesRegex(ValueError, r"pinned SHA256"):
            intake.read_json(trust, expected_sha256=expected)

    def test_retained_aliases_and_nested_outputs(self):
        receipt, library = self.run_stage("nested")
        self.assertEqual({x["record"]["id"] for x in receipt["semantic_records"]},
                         {"root:out", "root:semantic", "root:nested"})
        queried = [q["id"] for method, q in library.calls if method == "nativeQuery"]
        self.assertEqual(queried.count("root:out"), 1)
        self.assertEqual(queried.count("root:semantic"), 1)
        self.assertEqual(queried.count("root:nested"), 1)

    def test_rejects_conflicting_or_unbound_retained_references(self):
        for flaw in ("alias-type", "alias-resource", "unbound-output", "malformed-output", "wrong-view"):
            with self.subTest(flaw=flaw):
                with self.assertRaises(ValueError):
                    self.run_stage(flaw)
                self.assertFalse(self.out.exists())

    def test_export_requires_agreement_with_retained_resource(self):
        with self.assertRaisesRegex(ValueError, "descriptor"):
            self.run_stage("record-descriptor")
        self.assertFalse(self.out.exists())

    def test_export_requires_complete_descriptor(self):
        with self.assertRaisesRegex(ValueError, "descriptor"):
            self.run_stage("filename-absent")
        self.assertFalse(self.out.exists())

    def test_no_overwrite_and_pre_execution_digest(self):
        self.out.mkdir()
        marker = self.out / "existing"
        marker.write_bytes(b"preserve")
        with self.assertRaises(FileExistsError):
            self.run_stage()
        self.assertEqual(marker.read_bytes(), b"preserve")
        self.source.write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "Source bytes"):
            self.run_stage()

    def test_artifact_sync_failure_cannot_publish_candidate_receipt(self):
        real_fsync = os.fsync

        def fail_artifact_sync(fd):
            if stat.S_ISREG(os.fstat(fd).st_mode) and not (self.out / "receipt.finalizing").exists():
                raise OSError("test artifact durability failure")
            return real_fsync(fd)

        with patch("asterion_content_intake.os.fsync", side_effect=fail_artifact_sync):
            with self.assertRaisesRegex(OSError, "artifact durability"):
                self.run_stage()
        self.assertFalse(self.out.exists())

    @unittest.skipUnless(os.name == "posix", "Directory fsync is POSIX-specific")
    def test_receipt_publication_orders_artifact_and_directory_sync(self):
        real_fsync = os.fsync
        observed = []

        def observe(fd):
            st = os.fstat(fd)
            if stat.S_ISDIR(st.st_mode):
                kind = "output" if st.st_ino == self.out.stat().st_ino else "parent"
            else:
                kind = "receipt" if (self.out / "receipt.finalizing").exists() else "artifact"
            observed.append((kind, (self.out / "receipt.json").exists(), st.st_size))
            return real_fsync(fd)

        with patch("asterion_content_intake.os.fsync", side_effect=observe):
            self.run_stage()
        self.assertEqual([(kind, visible) for kind, visible, _ in observed],
                         [("artifact", False), ("receipt", False), ("parent", False),
                          ("output", False), ("output", True)])
        self.assertEqual(observed[0][2], len(FakeLibrary().raw))

    def test_runtime_identity_check_failure_leaves_no_receipt(self):
        def fail():
            raise ValueError("Runtime replaced")
        with self.assertRaisesRegex(ValueError, "Runtime replaced"):
            self.run_stage(runtime_identity={"fixture": True}, verify_runtime=fail)
        self.assertFalse(self.out.exists())


if __name__ == "__main__":
    unittest.main()
