#!/usr/bin/env python3
"""Single source-only preflight entry point for CI, Windows and Android scripts.

Never invokes UHT/UBT/UAT/UnrealEditor, packages, installs or runs the game.
--portable additionally compiles only independent, engine-free C++ test fixtures.
A passing receipt is not semantic reconciliation or native qualification.
"""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import platform
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
KIT = ROOT / 'Scripts/production/content_validation'
QUAL = ROOT / 'Scripts/production/qualification'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_kit(root):
    seen = set()
    errors = []
    for line in (root / 'SHA256SUMS.txt').read_text(encoding='utf-8').splitlines():
        match = re.fullmatch(r'([0-9a-f]{64})  (.+)', line)
        if not match:
            errors.append(f'invalid SHA256SUMS entry: {line!r}')
            continue
        expected, rel = match.groups()
        path = PurePosixPath(rel)
        if path.is_absolute() or '..' in path.parts or '\\' in rel or rel in seen:
            errors.append(f'invalid or duplicate checksum path: {rel}')
            continue
        seen.add(rel)
        actual = root / rel
        if not actual.resolve().is_relative_to(root.resolve()) or not actual.is_file():
            errors.append(f'missing/outside kit: {rel}')
        elif digest(actual) != expected:
            errors.append(f'checksum mismatch: {rel}')
    if not seen:
        errors.append('empty content kit checksum manifest')
    if errors:
        raise ValueError('\n'.join(errors))
    return len(seen)


def git(*args):
    return subprocess.check_output(['git', '-C', str(ROOT), *args],
                                   stderr=subprocess.STDOUT).decode('utf-8').strip()


def identity():
    head, tree = git('rev-parse', 'HEAD'), git('rev-parse', 'HEAD^{tree}')
    if not re.fullmatch(r'[0-9a-f]{40}', head) or not re.fullmatch(r'[0-9a-f]{40}', tree):
        raise ValueError('not an exact committed Git source identity')
    tracked = git('status', '--porcelain', '--untracked-files=no')
    inputs = git('status', '--porcelain', '--untracked-files=all', '--',
                 'Source', 'Config', 'Database', 'Plugins', 'Build', 'Content',
                 'Scripts', '.github', 'docs', 'OfflineGame.uproject')
    if tracked or inputs:
        raise ValueError('preflight requires clean tracked and source input paths:\n' + tracked + '\n' + inputs)
    return {'commit': head, 'tree': tree}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--portable', action='store_true', help='require GNU C++17 and independent numeric checks')
    p.add_argument('--report-dir', type=Path, help='new report directory, must not already exist')
    args = p.parse_args()
    if args.report_dir:
        report = args.report_dir.resolve()
        report.mkdir(parents=True, exist_ok=False)
    else:
        parent = ROOT / 'Saved/Automation/SourcePreflight'
        parent.mkdir(parents=True, exist_ok=True)
        report = Path(tempfile.mkdtemp(prefix='source-', dir=parent))

    result = {'schema': 'NOWORLD_SOURCE_PREFLIGHT_V1', 'status': 'FAIL',
              'started_utc': datetime.now(timezone.utc).isoformat(),
              'platform': platform.platform(), 'python': sys.version,
              'portable_requested': args.portable, 'checks': [],
              'semantic_reconciliation': 'NOT_CERTIFIED',
              'unreal_native_execution': 'NOT_RUN', 'android_package': 'NOT_RUN'}
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE='1')
    py = [sys.executable, '-B']

    def check(name, command=None, cwd=ROOT, operation=None, skip=False):
        row = {'name': name}
        result['checks'].append(row)
        if skip:
            row.update(status='NOT_RUN', reason='portable compiler checks not requested')
            print(f'[{name}] NOT_RUN', flush=True)
            return
        log = report / (name + '.log')
        code = 1
        try:
            if operation:
                output = str(operation()) + '\n'
                log.write_text(output, encoding='utf-8')
                code = 0
            else:
                row['command'] = [str(x) for x in command]
                with log.open('wb') as out:
                    code = subprocess.run(row['command'], cwd=cwd, env=env,
                                          stdout=out, stderr=subprocess.STDOUT, check=False).returncode
        except Exception as exc:
            with log.open('ab') as out:
                out.write(('\n' + repr(exc) + '\n').encode('utf-8'))
        row.update(status='PASS' if code == 0 else 'FAIL', exit_code=code,
                   log=log.name, sha256=digest(log))
        print(f'[{name}] {row["status"]}', flush=True)
        # Keep raw output in the report, and expose diagnostics in CI/terminal.
        print(log.read_text(encoding='utf-8', errors='replace'), flush=True)

    def verify_start():
        result.update(identity())
        return json.dumps({'commit': result['commit'], 'tree': result['tree']})

    def verify_end():
        end = identity()
        if any(result.get(key) != value for key, value in end.items()):
            raise ValueError('source identity changed during preflight')
        return json.dumps(end)

    check('source_identity_start', operation=verify_start)
    if result['checks'][0]['status'] == 'PASS':
        check('qualification_regressions', py + ['-m', 'unittest', 'discover',
              '-s', str(QUAL), '-p', 'test_*.py', '-v'])
        check('pre_unreal_contracts', py + [str(ROOT / 'Scripts/verify_pre_unreal_completeness.py')])
        check('unreal_cpp_reflection', py + [str(ROOT / 'Scripts/verify_unreal_cpp.py')])
        check('unreal_module_inputs', py + [str(ROOT / 'Scripts/unreal_module_preflight.py')])
        check('repository_contracts', py + [str(ROOT / 'Scripts/validate_repo.py')])
        check('authority_inventory', py + [str(ROOT / 'Scripts/validate_requirement_source_register.py')])
        check('content_kit_integrity', operation=lambda: f'{verify_kit(KIT)} checksums verified')
        check('asterion_intake', py + [str(ROOT / 'Scripts/production/test_asterion_content_intake.py')])
        check('asterion_character_import', py + [str(ROOT / 'Scripts/production/test_character_package_import.py')])
        check('content_lifecycle', py + ['-m', 'unittest', 'discover', '-s', 'tests', '-v'], cwd=KIT)
        check('cooked_registry', py + ['-m', 'unittest', 'discover', '-s', 'scripts',
              '-p', 'test_cooked_registry_contract.py', '-v'], cwd=KIT)
        compiler = os.environ.get('CXX', 'g++')
        executable = report / ('portable-arithmetic.exe' if os.name == 'nt' else 'portable-arithmetic')
        check('portable_compiler', [compiler, '--version'], skip=not args.portable)
        check('portable_arithmetic_compile', [compiler, '-std=c++17', '-O2', '-Wall', '-Wextra',
              '-Werror', '-fsanitize=undefined', '-fno-sanitize-recover=all',
              '-I', str(ROOT / 'Source/OfflineGame/Public/Math'),
              str(QUAL / 'verify_checked_combat_arithmetic.cpp'), '-o', str(executable)],
              skip=not args.portable)
        check('portable_arithmetic_execute', [str(executable)], skip=not args.portable)
        check('portable_negative_def', py + [str(QUAL / 'verify_negative_def.py')], skip=not args.portable)
        check('source_identity_end', operation=verify_end)
    if all(row['status'] != 'FAIL' for row in result['checks']):
        result['status'] = 'PASS_PORTABLE_AND_STATIC' if args.portable else 'PASS_STATIC_ONLY'
    result['finished_utc'] = datetime.now(timezone.utc).isoformat()
    (report / 'receipt.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(f'{result["status"]}: {report / "receipt.json"}')
    return int(result['status'] == 'FAIL')


if __name__ == '__main__':
    sys.exit(main())
