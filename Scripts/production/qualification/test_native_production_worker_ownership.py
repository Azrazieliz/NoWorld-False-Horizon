"""Portable process-level tests; no Editor or native production claim."""
import pathlib
import subprocess
import sys
import tempfile
import unittest

NATIVE = pathlib.Path(__file__).resolve().parents[1] / 'content_validation' / 'native'
sys.path.insert(0, str(NATIVE))
from native_production_lock import (authorize_worker, claim_authorized_worker,
                                    claim_idle_worker, claim_output)


class NativeProductionWorkerOwnership(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.project = pathlib.Path(self.tmp.name).resolve() / 'OfflineGame.uproject'
        self.project.write_text('{}', encoding='utf-8')
        self.root = '/Game/NoWorld/Packages/ExactRevision'
        self.child_root = self.root + '/Assets'
        self.other = '/Game/NoWorld/Packages/OtherRevision'

    def authorize(self, scope):
        with claim_output(self.project, scope):
            with claim_idle_worker(self.project, scope) as path:
                return authorize_worker(path)

    def test_delayed_editor_cannot_enter_after_supersession(self):
        old = self.authorize(self.child_root)
        new = self.authorize(self.root)
        with self.assertRaisesRegex(ValueError, 'superseded'):
            with claim_authorized_worker(self.project, self.child_root, old):
                self.fail('A superseded worker was admitted')
        with self.assertRaisesRegex(ValueError, 'missing'):
            with claim_authorized_worker(self.project, self.root, None):
                self.fail('A worker without a token was admitted')
        with claim_authorized_worker(self.project, self.child_root, new):
            pass

    def test_live_orphan_retains_scope_and_recovery_after_exit(self):
        token = self.authorize(self.child_root)
        # The launcher has released its lock; the actual worker is separate.
        # This models a surviving Editor after the launcher dies.
        worker = (
            'import sys; sys.path.insert(0,sys.argv[1])\n'
            'from native_production_lock import claim_authorized_worker\n'
            'with claim_authorized_worker(sys.argv[2],sys.argv[3],sys.argv[4]):\n'
            ' print("READY",flush=True)\n'
            ' sys.stdin.read()\n'
        )
        process = subprocess.Popen(
            [sys.executable, '-B', '-c', worker, str(NATIVE), str(self.project),
             self.child_root, token], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True)
        try:
            self.assertEqual(process.stdout.readline().strip(), 'READY')
            with claim_output(self.project, self.root):
                with self.assertRaises(OSError):
                    with claim_idle_worker(self.project, self.root):
                        self.fail('An orphaned worker lost its actual output ownership')
            # Independent owning package scopes are unaffected.
            self.authorize(self.other)
        finally:
            process.kill()
            process.communicate(timeout=10)
        newer = self.authorize(self.root)
        with self.assertRaises(ValueError):
            with claim_authorized_worker(self.project, self.child_root, token):
                self.fail('A stale launch was readmitted')
        with claim_authorized_worker(self.project, self.root, newer):
            pass


if __name__ == '__main__':
    unittest.main()
