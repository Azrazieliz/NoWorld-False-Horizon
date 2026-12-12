"""Real Git and ZIP boundary tests; no Unreal or native competence claim."""
import hashlib
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from prepare_asterion_native import REL, require_clean_pin, verify_apk


class AsterionDependencyTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.upstream = self.root / "upstream"
        self.game = self.root / "game"
        for repo in (self.upstream, self.game):
            repo.mkdir()
            self.git(repo, "init", "-q")
            self.git(repo, "config", "user.email", "fixture@example.invalid")
            self.git(repo, "config", "user.name", "Qualification Fixture")
            self.git(repo, "config", "commit.gpgsign", "false")
        for rel in ("native/include/asterion.h", "native/Cargo.toml", "native/Cargo.lock"):
            path = self.upstream / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("isolated dependency fixture\n", encoding="utf-8")
        self.git(self.upstream, "add", ".")
        self.git(self.upstream, "commit", "-qm", "fixture")
        self.revision = self.git(self.upstream, "rev-parse", "HEAD")
        self.tree = self.git(self.upstream, "rev-parse", "HEAD^{tree}")
        self.git(self.game, "-c", "protocol.file.allow=always", "submodule", "add",
                 str(self.upstream), REL)
        self.git(self.game, "commit", "-qm", "pinned fixture")

    @staticmethod
    def git(repo, *args):
        return subprocess.check_output(["git", "-C", str(repo), *args],
                                       encoding="utf-8").strip()

    def check(self, materialize=False, revision=None, tree=None):
        return require_clean_pin(self.game, materialize,
                                 revision=revision or self.revision, tree=tree or self.tree)

    def test_exact_clean_materialized_gitlink(self):
        self.assertEqual(self.check(), self.game / REL)

    def test_wrong_expected_tree_rejected(self):
        with self.assertRaisesRegex(ValueError, "revision/tree"):
            self.check(tree="0" * 40)

    def test_wrong_gitlink_rejected(self):
        with self.assertRaisesRegex(ValueError, "gitlink"):
            self.check(revision="0" * 40)

    def test_dirty_source_is_not_overwritten(self):
        header = self.game / REL / "native/include/asterion.h"
        header.write_text("local change", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "local changes"):
            self.check(True)
        self.assertEqual(header.read_text(), "local change")

    def test_untracked_source_is_not_overwritten(self):
        file = self.game / REL / "local.rs"
        file.write_text("preserve")
        with self.assertRaisesRegex(ValueError, "local changes"):
            self.check(True)
        self.assertTrue(file.is_file())

    def test_missing_dependency_materialized_only_when_requested(self):
        self.git(self.game, "submodule", "deinit", "--", REL)
        with self.assertRaisesRegex(ValueError, "not materialized"):
            self.check()
        with patch.dict(os.environ, {"GIT_ALLOW_PROTOCOL": "file"}):
            self.assertEqual(self.check(True), self.game / REL)
        self.assertEqual(self.git(self.game / REL, "rev-parse", "HEAD"), self.revision)

    def test_uninitialized_nonempty_directory_is_preserved(self):
        self.git(self.game, "submodule", "deinit", "--", REL)
        source = self.game / REL
        source.mkdir(parents=True, exist_ok=True)
        existing = source / "preserve.txt"
        existing.write_text("owner data")
        with self.assertRaisesRegex(ValueError, "Refusing to overwrite"):
            self.check(True)
        self.assertEqual(existing.read_text(), "owner data")


class AsterionApkEvidenceTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.apk = Path(self.temp.name) / "fixture.apk"
        self.payload = b"fixture bytes; not an actual shared library"
        self.digest = hashlib.sha256(self.payload).hexdigest()

    def write(self, entries):
        with zipfile.ZipFile(self.apk, "w") as archive:
            for name, payload in entries:
                archive.writestr(name, payload)

    def test_exact_bytes(self):
        self.write([("lib/arm64-v8a/libasterion_store.so", self.payload)])
        self.assertEqual(verify_apk(self.apk, self.digest), "exact_embedded_bytes_verified")

    def test_stale_binary_rejected_even_without_expected_bundle(self):
        self.write([("lib/arm64-v8a/libasterion_store.so", self.payload)])
        with self.assertRaisesRegex(ValueError, "stale"):
            verify_apk(self.apk, None)

    def test_wrong_bytes(self):
        self.write([("lib/arm64-v8a/libasterion_store.so", b"wrong")])
        with self.assertRaisesRegex(ValueError, "differs"):
            verify_apk(self.apk, self.digest)

    def test_wrong_abi_path(self):
        self.write([("lib/x86_64/libasterion_store.so", self.payload)])
        with self.assertRaisesRegex(ValueError, "exactly one"):
            verify_apk(self.apk, self.digest)

    def test_missing_bundle(self):
        self.write([])
        with self.assertRaisesRegex(ValueError, "exactly one"):
            verify_apk(self.apk, self.digest)
        self.assertEqual(verify_apk(self.apk, None), "not_bundled")

    def test_multiple_architectures_rejected(self):
        self.write([("lib/arm64-v8a/libasterion_store.so", self.payload),
                    ("lib/x86_64/libasterion_store.so", self.payload)])
        with self.assertRaisesRegex(ValueError, "exactly one"):
            verify_apk(self.apk, self.digest)
