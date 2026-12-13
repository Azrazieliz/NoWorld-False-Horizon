"""Portable mock-device decision regressions, never an actual Android install."""
import argparse
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from android_compatible_install import digest, install


class CompatibleInstallTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.apk = self.root / 'candidate.apk'
        self.apk.write_bytes(b'candidate')
        self.old = b'old'
        self.device = self.old
        self.signer = 'a' * 64
        self.old_signer = self.signer
        self.old_version = 1
        self.version = 2
        self.package = 'com.example.noworld'
        self.receipt = self.root / 'install.json'
        self.commands = []
        self.split = False
        self.corrupt_after = False
        self.retained = False
        self.args = argparse.Namespace(adb='adb', aapt='aapt', apksigner='apksigner',
            serial='target', apk=self.apk, package=self.package,
            signer=self.signer, sha256=digest(self.apk),
            receipt=self.receipt, allow_fresh_install=False)

    def run_tool(self, tool, *parts):
        self.commands.append((tool, *parts))
        if tool == 'aapt':
            data = Path(parts[-1]).read_bytes()
            version = self.old_version if data == self.old else self.version
            return f"package: name='{self.package}' versionCode='{version}' versionName='fixture'"
        if tool == 'apksigner':
            data = Path(parts[-1]).read_bytes()
            signer = self.old_signer if data == self.old else self.signer
            return 'Signer #1 certificate SHA-256 digest: ' + signer
        self.assertEqual(parts[:2], ('-s', 'target'))
        tail = parts[2:]
        if tail == ('get-state',):
            return 'device'
        if tail == ('shell', 'am', 'get-current-user'):
            return '0'
        if tail[:4] == ('shell', 'pm', 'list', 'packages'):
            return 'package:android\npackage:' + self.package if self.device or (self.retained and '-u' in tail) else 'package:android'
        if tail == ('shell', 'pm', 'list', 'users'):
            return 'Users:\n\tUserInfo{0:Owner:13} running'
        if tail[:3] == ('shell', 'pm', 'path'):
            return 'package:/data/app/base.apk' + ('\npackage:/data/app/split.apk' if self.split else '')
        if tail[0] == 'pull':
            Path(tail[2]).write_bytes(self.device)
            return '1 file pulled'
        if tail[0] == 'install':
            self.device = b'corrupt' if self.corrupt_after else self.apk.read_bytes()
            return 'Success'
        self.fail(f'unexpected mock call {tail}')

    def installs(self):
        return [cmd for cmd in self.commands if cmd[:4] == ('adb', '-s', 'target', 'install')]

    def test_exact_compatible_update(self):
        report = install(self.args, self.run_tool)
        self.assertEqual(report['status'], 'INSTALLED_BYTES_VERIFIED')
        self.assertEqual(report['installed_sha256'], self.args.sha256)
        self.assertEqual(report['previous']['version_code'], 1)
        self.assertFalse(report['saves_verified'])
        self.assertEqual(self.installs(), [('adb', '-s', 'target', 'install', '-r',
                                           '--user', '0', self.apk)])

    def test_wrong_signer_refuses_before_mutation(self):
        self.old_signer = 'b' * 64
        with self.assertRaisesRegex(ValueError, 'signing identity differs'):
            install(self.args, self.run_tool)
        self.assertFalse(self.installs())
        self.assertEqual(json.loads(self.receipt.read_text())['status'], 'REFUSED_BEFORE_INSTALL')

    def test_downgrade_refuses(self):
        self.old_version = 3
        with self.assertRaisesRegex(ValueError, 'downgrade'):
            install(self.args, self.run_tool)
        self.assertFalse(self.installs())

    def test_split_install_refused(self):
        self.split = True
        with self.assertRaisesRegex(ValueError, 'split APKs'):
            install(self.args, self.run_tool)
        self.assertFalse(self.installs())

    def test_fresh_requires_separate_authorization(self):
        self.device = None
        with self.assertRaisesRegex(ValueError, 'fresh installation requires'):
            install(self.args, self.run_tool)
        self.assertFalse(self.installs())

    def test_fresh_retained_package_refused(self):
        self.device = None
        self.retained = True
        self.args.allow_fresh_install = True
        with self.assertRaisesRegex(ValueError, 'retained or installed'):
            install(self.args, self.run_tool)
        self.assertFalse(self.installs())

    def test_explicit_fresh_install(self):
        self.device = None
        self.args.allow_fresh_install = True
        report = install(self.args, self.run_tool)
        self.assertEqual(report['operation'], 'authorized_fresh_install')
        self.assertEqual(self.installs(), [('adb', '-s', 'target', 'install',
                                           '--user', '0', self.apk)])

    def test_post_install_mismatch_not_certified_or_retried(self):
        self.corrupt_after = True
        with self.assertRaisesRegex(ValueError, 'Installed package bytes'):
            install(self.args, self.run_tool)
        self.assertEqual(len(self.installs()), 1)
        self.assertEqual(json.loads(self.receipt.read_text())['status'], 'INSTALL_UNVERIFIED')
