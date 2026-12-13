#!/usr/bin/env python3
"""Explicitly authorized, non-destructive single-APK install/update.

This is a local execution entry point, not native-build or gameplay evidence.
Never grants permissions, clears data, uninstalls, downgrades, or signs APKs.
"""
import argparse
import hashlib
import json
import re
import subprocess
import tempfile
from pathlib import Path


PACKAGE = re.compile(r'[A-Za-z][A-Za-z0-9_]*(?:\.[A-Za-z][A-Za-z0-9_]*)+')
# Android's own "android" package is a valid single-segment inventory entry.
# Target admission still requires a fully qualified application identity.
INVENTORY_PACKAGE = re.compile(r'[A-Za-z0-9_]+(?:\.[A-Za-z0-9_]+)*')
SHA = re.compile(r'[0-9a-f]{64}')
APK_PATH = re.compile(r'/[A-Za-z0-9._~+@%=/:-]+\.apk')
SERIAL = re.compile(r'[A-Za-z0-9._:-]+')


def digest(path):
    sha = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            sha.update(chunk)
    return sha.hexdigest()


def command(*args):
    # All device-originated arguments are validated before use; no shell
    # concatenation of a remote path or user-provided package/serial.
    result = subprocess.run([str(x) for x in args], capture_output=True,
                            text=True, encoding='utf-8', errors='strict',
                            check=False)
    if result.returncode:
        raise ValueError(f'{Path(str(args[0])).name} {args[1:3]} failed '
                         f'({result.returncode}): {result.stderr.strip()}')
    return result.stdout.strip()


def apk_identity(run, aapt, apksigner, apk):
    badging = run(aapt, 'dump', 'badging', apk)
    rows = [line for line in badging.splitlines() if line.startswith('package:')]
    if len(rows) != 1:
        raise ValueError('APK has no unique package identity')
    name = re.search(r"\bname='([^']+)'", rows[0])
    version = re.search(r"\bversionCode='([0-9]+)'", rows[0])
    major = re.search(r"\bversionCodeMajor='([0-9]+)'", rows[0])
    if not name or not PACKAGE.fullmatch(name[1]) or not version:
        raise ValueError('APK package identity or version code is invalid')
    low = int(version[1])
    high = int(major[1]) if major else 0
    if not 0 <= low <= 0xffffffff or not 0 <= high <= 0x7fffffff:
        raise ValueError('APK version code is out of range')
    combined = (high << 32) | low
    if combined <= 0:
        raise ValueError('APK has no positive version code')
    signature = run(apksigner, 'verify', '--print-certs', apk)
    signers = re.findall(r'^Signer #\d+ certificate SHA-256 digest:\s*([0-9a-fA-F]{64})\s*$',
                         signature, re.M)
    if not signers or len(signers) != len(set(x.lower() for x in signers)):
        raise ValueError('APK has no unambiguous verified signer set')
    return {'package': name[1], 'version_code': combined,
            'signers': sorted(x.lower() for x in signers)}


def packages(adb, user, include_retained=False):
    args = ['shell', 'pm', 'list', 'packages', '--user', user]
    if include_retained:
        args.append('-u')
    output = adb(*args)
    result = set()
    for line in output.splitlines():
        if not line.startswith('package:') or not INVENTORY_PACKAGE.fullmatch(line[8:]):
            raise ValueError('Unexpected Android package inventory response')
        result.add(line[8:])
    return result


def current_user(adb):
    user = adb('shell', 'am', 'get-current-user').strip()
    if not re.fullmatch(r'[0-9]+', user):
        raise ValueError('Cannot identify the active Android user')
    return user


def installed_path(adb, user, package):
    paths = adb('shell', 'pm', 'path', '--user', user, package).splitlines()
    # This project produces one APK. Never replace a split install with an
    # incomplete base-only artifact or silently discard its installed splits.
    if len(paths) != 1 or not paths[0].startswith('package:'):
        raise ValueError('Installed package is missing or uses split APKs')
    path = paths[0][8:]
    if not APK_PATH.fullmatch(path):
        raise ValueError('Unsafe or unrecognized installed APK path')
    return path


def ensure_fresh_absence(adb, active_user, package):
    # Package code can be shared across Android users. A fresh install must
    # not accidentally replace a retained/installed copy belonging to another.
    users = adb('shell', 'pm', 'list', 'users')
    ids = set(re.findall(r'UserInfo\{([0-9]+):', users))
    if active_user not in ids:
        raise ValueError('Cannot establish the complete Android user inventory')
    for user in sorted(ids):
        if package in packages(adb, user, include_retained=True):
            raise ValueError('Package is retained or installed for an Android user')


def compare_update(candidate, installed):
    if candidate['package'] != installed['package']:
        raise ValueError('Installed application identity differs')
    if candidate['signers'] != installed['signers']:
        raise ValueError('Installed signing identity differs; key rotation is not authorized')
    if candidate['version_code'] < installed['version_code']:
        raise ValueError('APK version would downgrade the installed application')


def save_receipt(path, record):
    path = Path(path)
    # A new receipt and unique same-directory temporary file; no stale success
    # may survive a failed/interruptible update attempt.
    with tempfile.NamedTemporaryFile(mode='w', encoding='utf-8',
                                     dir=path.parent, delete=False) as handle:
        scratch = Path(handle.name)
        json.dump(record, handle, indent=2)
        handle.write('\n')
        handle.flush()
        import os
        os.fsync(handle.fileno())
    scratch.replace(path)


def install(args, run=command):
    if not PACKAGE.fullmatch(args.package) or not SERIAL.fullmatch(args.serial):
        raise ValueError('Explicit Android package and device serial required')
    if not SHA.fullmatch(args.signer) or not SHA.fullmatch(args.sha256):
        raise ValueError('Exact candidate hash and expected signer required')
    receipt = Path(args.receipt)
    if receipt.exists():
        raise ValueError('Installation receipt already exists; use a new local run directory')
    record = {'schema': 'noworld.android.install_receipt.v1',
              'status': 'PREPARING', 'serial': args.serial,
              'package': args.package, 'candidate_sha256': args.sha256,
              'install_attempted': False, 'device_execution_verified': False,
              'saves_verified': False}
    save_receipt(receipt, record)

    def adb(*parts):
        return run(args.adb, '-s', args.serial, *parts)

    try:
        if digest(args.apk) != args.sha256:
            raise ValueError('Candidate APK differs from the build receipt')
        candidate = apk_identity(run, args.aapt, args.apksigner, args.apk)
        if candidate['package'] != args.package or args.signer not in candidate['signers']:
            raise ValueError('Candidate does not match the authorized package and signer')
        record['candidate'] = candidate
        if adb('get-state') != 'device':
            raise ValueError('Explicit target device is not connected and authorized')
        user = current_user(adb)
        record['android_user'] = user
        before = None
        before_hash = None
        if args.package in packages(adb, user):
            remote = installed_path(adb, user, args.package)
            # Pull only the installed public package APK to private local
            # scratch for actual signature verification. Never touch app data.
            with tempfile.TemporaryDirectory(dir=receipt.parent) as scratch:
                old_apk = Path(scratch) / 'installed.apk'
                adb('pull', remote, old_apk)
                before_hash = digest(old_apk)
                before = apk_identity(run, args.aapt, args.apksigner, old_apk)
            compare_update(candidate, before)
            record.update(operation='compatible_update', previous=before,
                          previous_sha256=before_hash)
        else:
            if not args.allow_fresh_install:
                raise ValueError('No existing package; fresh installation requires separate authorization')
            ensure_fresh_absence(adb, user, args.package)
            record['operation'] = 'authorized_fresh_install'

        # Revalidate just before installation, including the active Android
        # user and actual prior package bytes. Never bypass PackageManager.
        if current_user(adb) != user:
            raise ValueError('Active Android user changed during preparation')
        if digest(args.apk) != args.sha256:
            raise ValueError('Candidate APK changed during preparation')
        if before is not None:
            current_path = installed_path(adb, user, args.package)
            with tempfile.TemporaryDirectory(dir=receipt.parent) as scratch:
                prior = Path(scratch) / 'prior.apk'
                adb('pull', current_path, prior)
                if digest(prior) != before_hash:
                    raise ValueError('Installed APK changed during preparation')
        else:
            ensure_fresh_absence(adb, user, args.package)
        record.update(status='INSTALL_ATTEMPTED', install_attempted=True)
        save_receipt(receipt, record)
        # -r preserves existing app data; never pass -d, uninstall, clear,
        # grant-all, or use a different user. Fresh install uses no -r.
        options = ['-r'] if before is not None else []
        output = adb('install', *options, '--user', user, args.apk)
        if output.splitlines()[-1:] != ['Success']:
            raise ValueError('PackageManager did not report installation success')
        record['status'] = 'INSTALL_REPORTED_POSTCHECK_PENDING'
        save_receipt(receipt, record)
        if current_user(adb) != user:
            raise ValueError('Active Android user changed during installation')
        remote = installed_path(adb, user, args.package)
        with tempfile.TemporaryDirectory(dir=receipt.parent) as scratch:
            new_apk = Path(scratch) / 'installed.apk'
            adb('pull', remote, new_apk)
            installed_sha = digest(new_apk)
            actual = apk_identity(run, args.aapt, args.apksigner, new_apk)
        if installed_sha != args.sha256 or actual != candidate:
            raise ValueError('Installed package bytes or identity differ from the qualified candidate')
        record.update(status='INSTALLED_BYTES_VERIFIED', installed_sha256=installed_sha,
                      installed=actual)
        save_receipt(receipt, record)
        return record
    except Exception as error:
        record.update(status='INSTALL_UNVERIFIED' if record['install_attempted']
                      else 'REFUSED_BEFORE_INSTALL', error=str(error))
        save_receipt(receipt, record)
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('adb', 'aapt', 'apksigner', 'serial', 'apk', 'package',
                 'signer', 'sha256', 'receipt'):
        parser.add_argument('--' + name, required=True)
    parser.add_argument('--allow-fresh-install', action='store_true')
    args = parser.parse_args()
    try:
        print(json.dumps(install(args), indent=2))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(2, f'ANDROID_INSTALL_NOT_VERIFIED: {error}\n')


if __name__ == '__main__':
    main()
