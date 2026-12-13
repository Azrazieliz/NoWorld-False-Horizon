#!/usr/bin/env python3
"""Check exact project input paths and automation registration without Unreal.

Not a C++ compiler, UnrealHeaderTool, UnrealBuildTool, linker or cooker.
Engine/plugin includes not indexed here are deliberately left to native tools.
"""
import ast
from collections import defaultdict
import json
from pathlib import Path, PurePosixPath
import posixpath
import re
import subprocess
import sys
import xml.etree.ElementTree as ET

from unreal_reflection_preflight import LEX, after_macro, split_top, tokenize

ROOT = Path(__file__).resolve().parents[1]
MODULE = 'Source/OfflineGame/'
MACROS = {'IMPLEMENT_SIMPLE_AUTOMATION_TEST', 'IMPLEMENT_COMPLEX_AUTOMATION_TEST',
          'IMPLEMENT_CUSTOM_SIMPLE_AUTOMATION_TEST', 'IMPLEMENT_CUSTOM_COMPLEX_AUTOMATION_TEST'}
INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"([^"\n]+)"', re.M)


def strict_json(text):
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                raise ValueError(f'duplicate JSON key: {key}')
            result[key] = value
        return result
    return json.loads(text, object_pairs_hook=pairs)


def without_comments(source):
    return ''.join(
        ''.join('\n' if c == '\n' else ' ' for c in m.group())
        if m.group().startswith(('//', '/*')) else m.group()
        for m in LEX.finditer(source)
    )


def registration_details(source):
    tokens = tokenize(source)
    for i, t in enumerate(tokens):
        if t.value not in MACROS:
            continue
        end = after_macro(tokens, i)
        if end is None:
            continue
        args = split_top(tokens[i + 2:end - 1])
        name_index = 2 if t.value.startswith('IMPLEMENT_CUSTOM_') else 1
        if len(args) <= name_index:
            continue
        strings = [a.value for a in args[name_index]]
        if len(strings) == 4 and strings[0:2] == ['TEXT', '('] and strings[-1] == ')':
            strings = strings[2:3]
        if len(strings) != 1 or not strings[0].startswith('"'):
            continue
        try:
            name = json.loads(strings[0])
        except ValueError:
            continue
        flags = "".join(a.value for a in args[name_index+1]) if len(args)>name_index+1 else ""
        yield {"name": name, "line": t.line, "macro": t.value, "flags": flags}


def registrations(source):
    for entry in registration_details(source):
        yield entry["name"], entry["line"]


def editor_inventory(sources):
    """Literal test admission for the existing unattended Editor/NullRHI gate.

    Unknown contexts and dynamic test cases remain explicit. This is not
    the engine's own test registration or evidence of execution.
    """
    required, complex_tests, other = [], [], []
    recognized = {
        'EditorContext', 'ClientContext', 'ServerContext', 'CommandletContext',
        'ProgramContext', 'ApplicationContextMask', 'EngineFilter',
        'SmokeFilter', 'ProductFilter', 'PerfFilter', 'StressFilter',
        'NegativeFilter', 'NonNullRHI', 'RequiresNonNullRHI',
        'RequiresUser', 'Disabled'
    }
    for path, source in sorted(sources.items()):
        if not path.endswith('.cpp'):
            continue
        for entry in registration_details(source):
            name = entry['name']
            entry['path'] = path
            flags = entry['flags'].replace('EAutomationTestFlags::', '').replace(
                'EAutomationTestFlags_', '').replace('(', '').replace(')', '')
            parts = set(flags.split('|'))
            if not (name == 'OfflineGame' or name.startswith('OfflineGame.')):
                entry['reason'] = 'outside_OfflineGame_suite'
            elif not parts or not parts <= recognized:
                entry['reason'] = 'unresolved_literal_flags'
            elif parts & {'Disabled', 'NonNullRHI', 'RequiresNonNullRHI', 'RequiresUser'}:
                entry['reason'] = 'requires_distinct_execution_context_or_disabled'
            elif not parts & {'EditorContext', 'ApplicationContextMask'}:
                entry['reason'] = 'non_editor_context'
            elif 'COMPLEX' in entry['macro']:
                complex_tests.append(entry)
                continue
            else:
                required.append(entry)
                continue
            other.append(entry)
    return {'simple': required, 'complex': complex_tests, 'other': other}


def unresolved_editor_inventory(inventory):
    """Registrations accidentally outside the smoke suite or with unknown flags
    are defects, not intentional separate execution contexts."""
    return [entry for entry in inventory['other']
            if entry['reason'] in {'outside_OfflineGame_suite', 'unresolved_literal_flags'}]


def load_tracked_sources(root):
    tracked = set(subprocess.check_output(
        ['git', '-C', str(root), 'ls-files', '-z']).decode('utf-8').split('\0'))
    return {p[len(MODULE):]: (root / p).read_text(encoding='utf-8-sig')
            for p in sorted(tracked)
            if p.startswith(MODULE) and p.endswith(('.h', '.hpp', '.inl', '.cpp'))}


def required_names(source):
    tree = ast.parse(source)
    matches = [n.value for n in tree.body if isinstance(n, ast.Assign)
               and any(isinstance(t, ast.Name) and t.id == 'NAMES' for t in n.targets)]
    if len(matches) != 1:
        raise ValueError('one explicit native test NAMES list is required')
    names = ast.literal_eval(matches[0])
    if not isinstance(names, list) or not names or any(not isinstance(n, str) or not n for n in names):
        raise ValueError('invalid native test selection')
    if len(set(names)) != len(names):
        raise ValueError('duplicate required native test names')
    return names


# Gameplay admission must recognize the complete live lifecycle, including Grand.
# This catches the common direct comparison regression, not arbitrary C++ dataflow.
LIFECYCLE_ACTIVE = r'(?:FName\s*\(\s*)?TEXT\s*\(\s*"active"\s*\)(?:\s*\))?'
LIFECYCLE_MEMBER = r'(?:\.\s*|->\s*)LifecycleState'
LIFECYCLE_COMPARISON = re.compile(
    rf'(?:{LIFECYCLE_MEMBER}\s*(?:==|!=)\s*{LIFECYCLE_ACTIVE}|'
    rf'{LIFECYCLE_ACTIVE}\s*(?:==|!=)\s*\w+\s*{LIFECYCLE_MEMBER})')


def scan(sources, required):
    aliases = defaultdict(set)
    folded = defaultdict(set)
    errors = []
    observed = defaultdict(list)
    for path in sources:
        if not path.endswith(('.h', '.hpp', '.inl')):
            continue
        choices = {path, PurePosixPath(path).name}
        if path.startswith(('Public/', 'Private/')):
            choices.add(path.split('/', 1)[1])
        for alias in choices:
            aliases[alias].add(path)
            folded[alias.casefold()].add(alias)
    for path, source in sources.items():
        clean = without_comments(source)
        if not path.startswith('Private/Tests/'):
            for match in LIFECYCLE_COMPARISON.finditer(clean):
                errors.append(f'{path}:{clean.count(chr(10), 0, match.start())+1}: '
                              'direct active-only Manifestation check; review IsLiveLifecycle()')
        for match in INCLUDE.finditer(clean):
            inc = match.group(1).replace('\\', '/')
            if inc.endswith('.generated.h'):
                continue
            relative = posixpath.normpath(posixpath.join(posixpath.dirname(path), inc))
            if relative in aliases or inc in aliases:
                continue
            possible = folded.get(relative.casefold(), set()) | folded.get(inc.casefold(), set())
            if possible:
                errors.append(f'{path}:{clean.count(chr(10), 0, match.start())+1}: '
                              f'include case differs from indexed project header: {inc}; expected {sorted(possible)}')
        if path.endswith('.cpp'):
            for name, line in registrations(source):
                observed[name].append(f'{path}:{line}')
    for name, paths in sorted(observed.items()):
        if len(paths) > 1:
            errors.append(f'duplicate literal automation registration {name}: {", ".join(paths)}')
    for name in sorted(set(required) - observed.keys()):
        errors.append(f'required native test has no literal source registration: {name}')
    return errors, observed


def main():
    tracked = set(subprocess.check_output(
        ['git', '-C', str(ROOT), 'ls-files', '-z']).decode('utf-8').split('\0'))
    sources = load_tracked_sources(ROOT)
    if not sources:
        raise ValueError('no tracked project C++ sources')
    selection = required_names((ROOT / 'Scripts/production/content_validation/scripts/native_tests.py')
                               .read_text(encoding='utf-8'))
    errors, observed = scan(sources, selection)
    project = strict_json((ROOT / 'OfflineGame.uproject').read_text(encoding='utf-8-sig'))
    if project.get('EngineAssociation') != '5.8':
        errors.append('project EngineAssociation must remain 5.8')
    modules = [m for m in project.get('Modules', []) if m.get('Name') == 'OfflineGame']
    if len(modules) != 1 or modules[0].get('Type') != 'Runtime':
        errors.append('exactly one OfflineGame Runtime module is required')
    paths = ['Source/OfflineGame.Target.cs', 'Source/OfflineGameEditor.Target.cs',
             MODULE + 'OfflineGame.Build.cs', MODULE + 'OfflineGame_APL.xml']
    build = without_comments((ROOT / paths[2]).read_text(encoding='utf-8'))
    paths.extend(re.findall(r'"\$\(ProjectDir\)/([^"$*?]+)"', build))
    for path in paths:
        if path not in tracked or not (ROOT / path).is_file():
            errors.append(f'absent or untracked literal build input: {path}')
    try:
        ET.parse(ROOT / (MODULE + 'OfflineGame_APL.xml'))
    except (ET.ParseError, OSError) as exc:
        errors.append(f'Android plugin XML: {exc}')
    inventory = editor_inventory(sources)
    print(f'{len(sources)} project source files, {len(observed)} literal test registrations; '
          f'{len(selection)} selected native test names checked (NOT executed).')
    print(f"Native report inventory: {len(inventory['simple'])} editor simple, "
          f"{len(inventory['complex'])} editor complex, {len(inventory['other'])} other/unresolved (NOT executed).")
    for entry in inventory['other']:
        print('Separate native context:', entry['name'], entry['reason'], entry['flags'])
    for entry in unresolved_editor_inventory(inventory):
        errors.append(f"{entry['path']}:{entry['line']}: unresolved automation "
                      f"{entry['name']}: {entry['reason']}")
    for error in errors:
        print('ERROR:', error)
    return int(bool(errors))


if __name__ == '__main__':
    sys.exit(main())
