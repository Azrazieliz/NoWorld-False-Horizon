"""Portable archive, byte-custody and fail-closed SDK admission regressions.
These fixtures are not real libraries, native SDKs, APKs or execution evidence.
"""
import hashlib
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from asterion_android_closure import (
    ASSETS, LIBS, JNI, BUILD_RECEIPT, DSP_MANIFEST, unpack,
    verify_map, verify_staged, verify_apk_closure, validate,
)
from prepare_asterion_native import require_local_license, require_native_evidence

class AndroidClosureTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.stage = self.root / "stage"
        self.stage.mkdir()
        self.payload = {name: ("synthetic:" + name).encode() for name in LIBS | ASSETS}
        self.closure = {name: hashlib.sha256(data).hexdigest()
                        for name, data in self.payload.items()}

    def aar(self, omit=(), extras=()):
        path = self.root / "fixture.aar"
        with zipfile.ZipFile(path, "w") as archive:
            for name, data in self.payload.items():
                if name not in omit:
                    archive.writestr(JNI + name if name in LIBS else name, data)
            archive.writestr("classes.jar", b"fixture only")
            archive.writestr("AndroidManifest.xml", b"not admitted to game")
            for name, data in extras:
                archive.writestr(name, data)
        return path

    def apk(self, omit=(), replace=None, extras=()):
        path = self.root / "fixture.apk"
        with zipfile.ZipFile(path, "w") as archive:
            for name, data in self.payload.items():
                if name not in omit:
                    archive.writestr("lib/arm64-v8a/" + name if name in LIBS else name,
                                     replace.get(name, data) if replace else data)
            for name, data in extras:
                archive.writestr(name, data)
        return path

    def test_extract_exact_members_not_nexus_manifest_or_java_jar(self):
        self.assertEqual(unpack(self.aar(), self.stage), LIBS)
        self.assertEqual(verify_staged(self.stage, {"android_closure": self.closure}), self.closure)
        self.assertFalse((self.stage / "AndroidManifest.xml").exists())
        self.assertFalse((self.stage / "classes.jar").exists())

    def test_missing_acceleration_library_rejected(self):
        with self.assertRaisesRegex(ValueError, "complete WP09"):
            unpack(self.aar(omit={"libasterion_accel.so"}), self.stage)
        self.assertFalse(any(self.stage.iterdir()))

    def test_other_abi_and_unsafe_paths_refused(self):
        for name in ("jni/x86_64/libasterion_store.so", "../outside.so",
                     "assets/asterion/unknown.so"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                unpack(self.aar(extras=[(name, b"bad")]), self.stage)

    def test_nonempty_stage_preserved(self):
        existing = self.stage / "existing"
        existing.write_bytes(b"keep")
        with self.assertRaisesRegex(ValueError, "empty disposable"):
            unpack(self.aar(), self.stage)
        self.assertEqual(existing.read_bytes(), b"keep")

    def test_fixture_cannot_be_native_admission(self):
        unpack(self.aar(), self.stage)
        (self.stage / BUILD_RECEIPT).write_text(json.dumps({
            "schema": "asterion.phone-native-build/1", "qualificationFixtures": True
        }))
        with self.assertRaisesRegex(ValueError, "exact non-fixture"):
            validate(self.stage, LIBS, self.root, "a"*40, "b"*40, "unused", ())

    def test_staged_tamper_and_incomplete_manifest_refused(self):
        unpack(self.aar(), self.stage)
        (self.stage / DSP_MANIFEST).write_bytes(b"tamper")
        with self.assertRaisesRegex(ValueError, "differs from receipt"):
            verify_staged(self.stage, {"android_closure": self.closure})
        partial = dict(self.closure)
        del partial["libasterion_accel.so"]
        with self.assertRaisesRegex(ValueError, "incomplete"):
            verify_map(partial)

    def test_actual_zip_closure_exact_bytes(self):
        self.assertEqual(verify_apk_closure(self.apk(), self.closure),
                         "exact_android_native_closure_verified")

    def test_actual_zip_missing_or_altered_dsp_refused(self):
        for apk in (self.apk(omit={DSP_MANIFEST}),):
            with self.assertRaisesRegex(ValueError, "inventory"):
                verify_apk_closure(apk, self.closure)
        with self.assertRaisesRegex(ValueError, "differs from admitted bytes"):
            verify_apk_closure(self.apk(replace={DSP_MANIFEST: b"bad"}), self.closure)

    def test_stale_native_closure_in_unbundled_apk_refused(self):
        with self.assertRaisesRegex(ValueError, "inventory"):
            verify_apk_closure(self.apk(), None)
        self.assertEqual(verify_apk_closure(self.apk(omit=set(self.payload)), None), "not_bundled")

    def native_result(self):
        # Synthetic decision input only, not a native artifact or execution receipt.
        return {"platform": "Android/arm64-v8a",
                "binary_sha256": self.closure["libasterion_store.so"],
                "binary_evidence": "android_elf_exports_only_device_abi_not_invoked",
                "android_closure": dict(self.closure)}

    def test_strict_native_gate_rejects_unbundled(self):
        result = self.native_result()
        result.update(binary_sha256=None, binary_evidence="not_bundled", android_closure=None)
        with self.assertRaisesRegex(ValueError, "compiled Asterion"):
            require_native_evidence(result)

    def test_strict_native_gate_requires_actual_exports(self):
        result = self.native_result()
        result["binary_evidence"] = "architecture_and_receipt_verified_abi_not_invoked"
        with self.assertRaisesRegex(ValueError, "ELF export inspection"):
            require_native_evidence(result)

    def test_strict_native_gate_requires_complete_matching_closure(self):
        result = self.native_result()
        require_native_evidence(result)
        result["android_closure"].pop("libasterion_accel.so")
        with self.assertRaisesRegex(ValueError, "incomplete"):
            require_native_evidence(result)
        result = self.native_result()
        result["binary_sha256"] = "a" * 64
        with self.assertRaisesRegex(ValueError, "store digest"):
            require_native_evidence(result)

    def test_strict_native_gate_requires_both_apk_checks(self):
        result = self.native_result()
        result.update(apk_evidence="exact_embedded_bytes_verified",
                      android_closure_evidence="not_bundled")
        with self.assertRaisesRegex(ValueError, "complete embedded"):
            require_native_evidence(result)
        result["android_closure_evidence"] = "exact_android_native_closure_verified"
        require_native_evidence(result)

    def test_strict_win64_gate_requires_real_abi_evidence(self):
        result = {"platform": "Win64", "binary_sha256": "a" * 64, "binary_evidence": "not_bundled"}
        with self.assertRaisesRegex(ValueError, "ABI invocation"):
            require_native_evidence(result)
        result["binary_evidence"] = "actual_win64_abi_version_and_exports"
        require_native_evidence(result)

    def test_unlicensed_build_cannot_proceed(self):
        with patch.dict(os.environ, {"ASTERION_QAIRT_LOCAL_LICENSE_ACK": "0"}):
            with self.assertRaisesRegex(ValueError, "licensing acknowledgement"):
                require_local_license()

if __name__ == "__main__":
    unittest.main()
