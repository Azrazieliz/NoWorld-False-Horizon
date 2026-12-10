#!/usr/bin/env python3
"""Verify frozen authority provenance and clause inventory, never semantic completion."""
from collections import Counter
import json
from pathlib import Path
import re
import subprocess
import sys

from unreal_module_preflight import strict_json

ROOT = Path(__file__).resolve().parents[1]
REGISTER = 'docs/production/REQUIREMENT_SOURCE_REGISTER_20261210.json'
SHA = re.compile(r'[0-9a-f]{40}\Z')


def git_tree(root):
    raw = subprocess.check_output(['git', '-C', str(root), 'ls-tree', '-r', '-z', 'HEAD'])
    result = {}
    for entry in raw.split(b'\0'):
        if not entry:
            continue
        metadata, path = entry.split(b'\t', 1)
        mode, kind, oid = metadata.decode('ascii').split()
        if kind == 'blob':
            result[path.decode('utf-8')] = oid
    return result


def validate(data, tree, read):
    errors = []
    counts = Counter()
    statuses = Counter()
    seen_paths, ids = set(), set()
    domains = data['source_domains']

    def check_path(row, label):
        path = row['path']
        if path in seen_paths:
            errors.append(f'{label}: repeated authority path {path}')
        seen_paths.add(path)
        if not SHA.fullmatch(row['git_blob']) or tree.get(path) != row['git_blob']:
            errors.append(f'{label}: authority blob changed or missing: {path}')
        return path

    def span(value, lo, hi, label):
        if (not isinstance(value, list) or len(value) != 2 or
                any(type(x) is not int for x in value) or not lo <= value[0] <= value[1] <= hi):
            errors.append(f'{label}: invalid source range {value!r} in [{lo}, {hi}]')
            return None
        return value

    if data['schema'] != 'NOWORLD_REQUIREMENT_SOURCE_REGISTER_V2':
        errors.append('unexpected requirement register schema')
    if not data['documents'] or not data['additional_detailed_source_references'] or not domains:
        errors.append('authority inventory cannot be empty')
    for doc in data['documents']:
        counts['documents'] += 1
        path = check_path(doc, 'primary')
        lines = read(path).splitlines()
        n = len(lines)
        counts['source_lines'] += n
        if n != doc['line_count']:
            errors.append(f'{path}: indexed {doc["line_count"]} lines, observed {n}')
        next_line = 1
        for section in doc['sections']:
            counts['sections'] += 1
            label = section['id']
            if label in ids:
                errors.append(f'duplicate section id: {label}')
            ids.add(label)
            status = section['source_review']
            if not isinstance(status, str) or not status:
                errors.append(f'{label}: missing review disposition')
            statuses[status] += 1
            if not section['domains'] or any(d not in domains for d in section['domains']):
                errors.append(f'{label}: invalid source domain')
            area = span(section['source_range'], 1, n, label)
            if area is None:
                continue
            start, end = area
            if start != next_line:
                errors.append(f'{label}: missing or overlapping section coverage at {next_line}')
            next_line = end + 1
            covered = set()
            last = start - 1
            for block in section['blocks']:
                counts['nonblank_blocks'] += 1
                bounds = span(block, start, end, label)
                if bounds is None:
                    continue
                a, b = bounds
                if a <= last:
                    errors.append(f'{label}: overlapping or out-of-order nonblank blocks')
                last = b
                covered.update(range(a, b + 1))
            actual = {i for i in range(start, end + 1) if lines[i - 1].strip()}
            if covered != actual:
                errors.append(f'{label}: nonblank block inventory differs from authority lines')
            for disposition in section.get('semantic_dispositions', []):
                counts['semantic_dispositions'] += 1
                span(disposition['source_range'], start, end, label + ' disposition')
                if not SHA.fullmatch(disposition['evidence_commit']):
                    errors.append(f'{label}: invalid evidence commit')
                for source in disposition['source_paths']:
                    if source not in tree:
                        errors.append(f'{label}: disposition source missing: {source}')
        if next_line != n + 1:
            errors.append(f'{path}: unindexed trailing lines')
    for ref in data['additional_detailed_source_references']:
        counts['additional_references'] += 1
        check_path(ref, 'detailed')
    counts['source_domains'] = len(domains)
    for key in ('documents', 'source_lines', 'sections', 'nonblank_blocks',
                'source_domains', 'additional_references'):
        if data['counts'].get(key) != counts[key]:
            errors.append(f'{key}: declared {data["counts"].get(key)}, observed {counts[key]}')
    return errors, counts, statuses


def main():
    data = strict_json((ROOT / REGISTER).read_text(encoding='utf-8'))
    errors, counts, statuses = validate(data, git_tree(ROOT),
                                      lambda p: (ROOT / p).read_text(encoding='utf-8'))
    for error in errors:
        print('ERROR:', error)
    print(json.dumps({'inventory': dict(counts), 'review_statuses': dict(statuses),
                      'semantic_completion': 'NOT_CERTIFIED_BY_INVENTORY_CHECK'}, indent=2))
    return int(bool(errors))


if __name__ == '__main__':
    sys.exit(main())
